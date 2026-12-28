/* Synthetic tests for the C runtime guest VFS (qs_vfs). No game data. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <direct.h>
#include <process.h>
#define qs_mkdir(p) _mkdir(p)
#define qs_rmdir(p) _rmdir(p)
#define qs_getpid() _getpid()
#else
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#define qs_mkdir(p) mkdir((p), 0700)
#define qs_rmdir(p) rmdir(p)
#define qs_getpid() getpid()
#endif

#include "qs_vfs.h"

static int failures = 0;
static int checks = 0;

#define CHECK(cond)                                                          \
    do {                                                                     \
        checks++;                                                            \
        if (!(cond)) {                                                       \
            failures++;                                                      \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
        }                                                                    \
    } while (0)

static int host_exists(const char *path) {
    FILE *fp = fopen(path, "rb");
    if (fp == NULL) {
        return 0;
    }
    fclose(fp);
    return 1;
}

static int write_host(const char *path, const char *text) {
    FILE *fp = fopen(path, "wb");
    size_t n = strlen(text);
    if (fp == NULL) {
        return 0;
    }
    if (n > 0u && fwrite(text, 1u, n, fp) != n) {
        fclose(fp);
        return 0;
    }
    fclose(fp);
    return 1;
}

typedef struct ListResult {
    char names[16][64];
    int is_dir[16];
    int count;
} ListResult;

static int list_cb(void *user, const char *name, uint32_t name_len,
                   int is_dir) {
    ListResult *r = (ListResult *)user;
    if (r->count < 16) {
        uint32_t n = name_len < 63u ? name_len : 63u;
        memcpy(r->names[r->count], name, n);
        r->names[r->count][n] = '\0';
        r->is_dir[r->count] = is_dir;
        r->count++;
    }
    return 0;
}

static int list_has(const ListResult *r, const char *name, int is_dir) {
    int i;
    for (i = 0; i < r->count; i++) {
        if (strcmp(r->names[i], name) == 0 && r->is_dir[i] == is_dir) {
            return 1;
        }
    }
    return 0;
}

int main(void) {
    char cwd[256];
    char base[320], bundle[340], data[340];
    char p[512], out[QS_VFS_PATH_MAX], host[QS_VFS_PATH_MAX];
    QsVfs vfs;
    int st, writable, is_dir;
    uint32_t size, got;
    uint8_t *buf;
    long pid = (long)qs_getpid();

    /* ---- path normalization: traversal, backslash, control chars ----- */
    CHECK(qs_vfs_normalize_path("/", "/a/b/../c/./d", out, sizeof out) ==
          QS_OK);
    CHECK(strcmp(out, "/a/c/d") == 0);
    CHECK(qs_vfs_normalize_path("/var/mobile/Documents", "foo/../bar", out,
                                sizeof out) == QS_OK);
    CHECK(strcmp(out, "/var/mobile/Documents/bar") == 0);
    CHECK(qs_vfs_normalize_path("/", "rel/./x/", out, sizeof out) == QS_OK);
    CHECK(strcmp(out, "/rel/x") == 0);
    CHECK(qs_vfs_normalize_path("/", "/..", out, sizeof out) == QS_ERR_RANGE);
    CHECK(qs_vfs_normalize_path("/", "/a/../../x", out, sizeof out) ==
          QS_ERR_RANGE);
    CHECK(qs_vfs_normalize_path("/", "/a\\..\\b", out, sizeof out) ==
          QS_ERR_RANGE);
    CHECK(qs_vfs_normalize_path("/", "/a\x01" "b", out, sizeof out) ==
          QS_ERR_RANGE);
    CHECK(qs_vfs_normalize_path("/", "/", out, sizeof out) == QS_OK);
    CHECK(strcmp(out, "/") == 0);
    {
        char long_path[600];
        memset(long_path, 'a', 599);
        long_path[0] = '/';
        long_path[599] = '\0';
        CHECK(qs_vfs_normalize_path("/", long_path, out, sizeof out) ==
              QS_ERR_RANGE);
    }

    /* ---- temp bundle and data roots ---------------------------------- */
    if (getcwd(cwd, sizeof cwd) == NULL) {
        strcpy(cwd, ".");
    }
    snprintf(base, sizeof base, "%s/qs_vfs_test_%ld", cwd, pid);
    snprintf(bundle, sizeof bundle, "%s/bundle", base);
    snprintf(data, sizeof data, "%s/data", base);
    (void)qs_mkdir(base);
    (void)qs_mkdir(bundle);
    (void)qs_mkdir(data);
    snprintf(p, sizeof p, "%s/Textures", bundle);
    (void)qs_mkdir(p);
    snprintf(p, sizeof p, "%s/Textures/City.PNG", bundle);
    CHECK(write_host(p, "PNGDATA"));
    snprintf(p, sizeof p, "%s/Dup.txt", bundle);
    CHECK(write_host(p, "one"));
    snprintf(p, sizeof p, "%s/dup.txt", bundle);
    CHECK(write_host(p, "two"));
    snprintf(p, sizeof p, "%s/Documents", data);
    (void)qs_mkdir(p);
    snprintf(p, sizeof p, "%s/Documents/saves", data);
    (void)qs_mkdir(p);
    snprintf(p, sizeof p, "%s/Documents/saves/slot1.dat", data);
    CHECK(write_host(p, "SAVE"));

    CHECK(qs_vfs_init(&vfs, bundle, data) == QS_OK);
    CHECK(strcmp(vfs.cwd, "/") == 0);

    /* ---- bundle mapping and exact read ------------------------------- */
    CHECK(qs_vfs_resolve_host(
              &vfs,
              "/var/mobile/Applications/Quarkstar/gangstar4.app/Textures/"
              "City.PNG",
              host, sizeof host, &writable, &is_dir) == QS_OK);
    CHECK(writable == 0);
    CHECK(is_dir == 0);
    CHECK(qs_vfs_read(&vfs,
                      "/var/mobile/Applications/Quarkstar/gangstar4.app/"
                      "Textures/City.PNG",
                      &buf, &size) == QS_OK);
    CHECK(size == 7u && memcmp(buf, "PNGDATA", 7) == 0);
    free(buf);
    CHECK(vfs.host_hits >= 2u);
    CHECK(vfs.memory_hits == 0u);

    /* ---- case-insensitive host resolution ---------------------------- */
    CHECK(qs_vfs_resolve_host(
              &vfs,
              "/var/mobile/Applications/Quarkstar/gangstar4.app/textures/"
              "city.png",
              host, sizeof host, &writable, &is_dir) == QS_OK);
    CHECK(qs_vfs_read(&vfs,
                      "/var/mobile/Applications/Quarkstar/gangstar4.app/"
                      "TEXTURES/CITY.PNG",
                      &buf, &size) == QS_OK);
    CHECK(size == 7u && memcmp(buf, "PNGDATA", 7) == 0);
    free(buf);

    /* Ambiguous case collision must be reported, not guessed. This can only
     * exist on a case-sensitive host; case-insensitive hosts (default macOS,
     * Windows) resolve via the OS and have no ambiguity. */
    {
        int insens;
        /* Probe the ALL-CAPS spelling: it only opens on a case-insensitive
         * host. On a case-sensitive host neither "Dup.txt" nor "dup.txt"
         * matches "DUP.TXT", so the two files are a genuine collision. */
        snprintf(p, sizeof p, "%s/DUP.TXT", bundle);
        {
            FILE *probe = fopen(p, "rb");
            insens = probe != NULL;
            if (probe != NULL) {
                fclose(probe);
            }
        }
        st = qs_vfs_resolve_host(
            &vfs,
            "/var/mobile/Applications/Quarkstar/gangstar4.app/DUP.TXT",
            host, sizeof host, &writable, &is_dir);
        if (insens) {
            CHECK(st == QS_OK);
        } else {
            CHECK(st == QS_ERR_FORMAT);
            CHECK(vfs.ambiguities == 1u);
        }
    }

    /* ---- data root is writable and read-through ---------------------- */
    CHECK(qs_vfs_resolve_host(&vfs, "/var/mobile/Documents/saves/slot1.dat",
                              host, sizeof host, &writable, &is_dir) ==
          QS_OK);
    CHECK(writable == 1 && is_dir == 0);
    CHECK(qs_vfs_read(&vfs, "/var/mobile/Documents/saves/slot1.dat", &buf,
                      &size) == QS_OK);
    CHECK(size == 4u && memcmp(buf, "SAVE", 4) == 0);
    free(buf);
    CHECK(qs_vfs_map_guest(
              &vfs, "/var/mobile/Applications/Quarkstar/gangstar4.app/x/y",
              host, sizeof host, &writable) == QS_OK);
    CHECK(writable == 0);
    CHECK(qs_vfs_resolve_host(&vfs, "/private/elsewhere/file", host,
                              sizeof host, &writable, &is_dir) ==
          QS_ERR_NOT_FOUND);

    /* ---- synthetic memory layer and relative paths ------------------- */
    CHECK(qs_vfs_mem_mkdir(&vfs, "/var/mobile/Documents/sub") == QS_OK);
    CHECK(qs_vfs_mem_write(&vfs, "/var/mobile/Documents/sub/a.txt",
                           (const uint8_t *)"hello", 5u) == QS_OK);
    CHECK(qs_vfs_set_cwd(&vfs, "/var/mobile/Documents") == QS_OK);
    CHECK(strcmp(vfs.cwd, "/var/mobile/Documents") == 0);
    CHECK(qs_vfs_mem_read(&vfs, "sub/a.txt", (uint8_t *)out, 5u, &got) ==
          QS_OK);
    CHECK(got == 5u && memcmp(out, "hello", 5) == 0);
    CHECK(qs_vfs_mem_stat(&vfs, "sub", &size, &is_dir) == QS_OK);
    CHECK(is_dir == 1);
    CHECK(qs_vfs_mem_stat(&vfs, "sub/a.txt", &size, &is_dir) == QS_OK);
    CHECK(size == 5u && is_dir == 0);
    CHECK(qs_vfs_mem_write(&vfs, "sub/a.txt", (const uint8_t *)"HELLO!", 6u) ==
          QS_OK);
    CHECK(qs_vfs_read(&vfs, "sub/a.txt", &buf, &size) == QS_OK);
    CHECK(size == 6u && memcmp(buf, "HELLO!", 6) == 0);
    free(buf);
    CHECK(vfs.memory_hits >= 1u);
    CHECK(qs_vfs_read(&vfs, "../../../../etc/passwd", &buf, &size) ==
          QS_ERR_RANGE);
    CHECK(vfs.rejections >= 1u);
    CHECK(qs_vfs_set_cwd(&vfs, "/") == QS_OK);

    /* ---- directory listing merges memory and host entries ------------ */
    {
        ListResult lr;
        memset(&lr, 0, sizeof lr);
        CHECK(qs_vfs_mem_write(
                  &vfs,
                  "/var/mobile/Applications/Quarkstar/gangstar4.app/Textures/"
                  "Memory.bin",
                  (const uint8_t *)"M", 1u) == QS_OK);
        CHECK(qs_vfs_listdir(
                  &vfs,
                  "/var/mobile/Applications/Quarkstar/gangstar4.app/Textures",
                  list_cb, &lr) == QS_OK);
        CHECK(list_has(&lr, "City.PNG", 0));
        CHECK(list_has(&lr, "Memory.bin", 0));
        CHECK(lr.count == 2);
    }

    /* ---- memory flush to writable data root -------------------------- */
    {
        uint32_t exported = 0u, skipped = 0u;
        QsVfs vfs2;
        uint8_t *hbuf = NULL;
        uint32_t hsize = 0u;
        CHECK(qs_vfs_mem_write(
                  &vfs, "/var/mobile/Documents/exported.txt",
                  (const uint8_t *)"FLUSHED", 7u) == QS_OK);
        CHECK(qs_vfs_mem_write(
                  &vfs,
                  "/var/mobile/Applications/Quarkstar/gangstar4.app/"
                  "not_exported.txt",
                  (const uint8_t *)"NO", 2u) == QS_OK);
        CHECK(qs_vfs_export_memory(&vfs, &exported, &skipped) == QS_OK);
        CHECK(exported >= 1u);
        CHECK(skipped >= 1u);
        snprintf(p, sizeof p, "%s/Documents/exported.txt", data);
        CHECK(host_exists(p));
        snprintf(p, sizeof p, "%s/not_exported.txt", bundle);
        CHECK(!host_exists(p));
        CHECK(qs_vfs_init(&vfs2, bundle, data) == QS_OK);
        CHECK(qs_vfs_mem_read(&vfs2, "/var/mobile/Documents/exported.txt",
                              (uint8_t *)out, sizeof out, &got) ==
              QS_ERR_NOT_FOUND);
        CHECK(qs_vfs_read(&vfs2, "/var/mobile/Documents/exported.txt",
                          &hbuf, &hsize) == QS_OK);
        CHECK(hsize == 7u && memcmp(hbuf, "FLUSHED", 7) == 0);
        free(hbuf);
        qs_vfs_destroy(&vfs2);
        snprintf(p, sizeof p, "%s/Documents/exported.txt", data);
        (void)remove(p);
    }

    /* ---- remove and missing paths ------------------------------------ */
    CHECK(qs_vfs_mem_remove(&vfs, "/var/mobile/Documents/sub/a.txt") ==
          QS_OK);
    CHECK(qs_vfs_mem_remove(&vfs, "/var/mobile/Documents/sub/a.txt") ==
          QS_ERR_NOT_FOUND);
    CHECK(qs_vfs_stat(&vfs, "/var/mobile/Documents/nope.dat", &size,
                      &is_dir) == QS_ERR_NOT_FOUND);

    qs_vfs_destroy(&vfs);

    /* Clean up the synthetic host tree. */
    snprintf(p, sizeof p, "%s/Documents/saves/slot1.dat", data);
    (void)remove(p);
    snprintf(p, sizeof p, "%s/Documents/saves", data);
    (void)qs_rmdir(p);
    snprintf(p, sizeof p, "%s/Documents", data);
    (void)qs_rmdir(p);
    snprintf(p, sizeof p, "%s/dup.txt", bundle);
    (void)remove(p);
    snprintf(p, sizeof p, "%s/Dup.txt", bundle);
    (void)remove(p);
    snprintf(p, sizeof p, "%s/Textures/City.PNG", bundle);
    (void)remove(p);
    snprintf(p, sizeof p, "%s/Textures", bundle);
    (void)qs_rmdir(p);
    (void)qs_rmdir(bundle);
    (void)qs_rmdir(data);
    (void)qs_rmdir(base);

    printf("qs_vfs_tests: %d checks, %d failure(s)\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
