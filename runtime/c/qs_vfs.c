/* Quarkstar guest virtual file system implementation. */
#include "qs_vfs.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <direct.h>
#include <io.h>
#include <sys/stat.h>
#else
#include <dirent.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/types.h>
#endif

static int vfs_host_stat(const char *path, int *is_dir, uint64_t *size) {
#if defined(_WIN32)
    struct _stat64 st;
    if (_stat64(path, &st) != 0) {
        return 0;
    }
    if (is_dir != NULL) {
        *is_dir = ((st.st_mode & _S_IFDIR) != 0) ? 1 : 0;
    }
    if (size != NULL) {
        *size = (uint64_t)st.st_size;
    }
#else
    struct stat st;
    if (stat(path, &st) != 0) {
        return 0;
    }
    if (is_dir != NULL) {
        *is_dir = S_ISDIR(st.st_mode) ? 1 : 0;
    }
    if (size != NULL) {
        *size = (uint64_t)st.st_size;
    }
#endif
    return 1;
}

#if !defined(_WIN32)
static int vfs_strcasecmp(const char *a, const char *b) {
    return strcasecmp(a, b);
}
#endif

static int copy_string(char *dst, size_t cap, const char *src) {
    size_t n;
    if (dst == NULL || cap == 0u || src == NULL) {
        return QS_ERR_ARG;
    }
    n = strlen(src);
    if (n >= cap) {
        return QS_ERR_RANGE;
    }
    memcpy(dst, src, n + 1u);
    return QS_OK;
}

static int join_path(char *out, size_t cap, const char *root,
                     const char *rel) {
    size_t rl = strlen(root);
    size_t sl = rel != NULL ? strlen(rel) : 0u;
    int need_slash;
    if (rl == 0u) {
        return QS_ERR_ARG;
    }
    need_slash = !(rl == 1u && root[0] == '/') && sl > 0u;
    if (rl + (size_t)(need_slash ? 1u : 0u) + sl + 1u > cap) {
        return QS_ERR_RANGE;
    }
    memcpy(out, root, rl);
    if (need_slash) {
        out[rl++] = '/';
    }
    if (sl > 0u) {
        memcpy(out + rl, rel, sl);
    }
    out[rl + sl] = '\0';
    return QS_OK;
}

static int path_exists(const char *path) {
    return vfs_host_stat(path, NULL, NULL);
}

/* Case-insensitive lookup of one component in a host directory (POSIX only;
 * Windows file systems are already case-insensitive). Returns 1 on a unique
 * match, 0 on no match, -1 on an ambiguous match. */
static int find_ci_component(const char *dir, const char *want, char *actual,
                             size_t actual_cap) {
#if defined(_WIN32)
    (void)dir;
    (void)want;
    (void)actual;
    (void)actual_cap;
    return 0;
#else
    DIR *d = opendir(dir);
    struct dirent *ent;
    int matches = 0;
    char found[QS_VFS_PATH_MAX];
    if (d == NULL) {
        return 0;
    }
    found[0] = '\0';
    while ((ent = readdir(d)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) {
            continue;
        }
        if (vfs_strcasecmp(ent->d_name, want) == 0) {
            matches++;
            if (matches == 1) {
                size_t n = strlen(ent->d_name);
                if (n >= sizeof found) {
                    closedir(d);
                    return 0;
                }
                memcpy(found, ent->d_name, n + 1u);
            }
        }
    }
    closedir(d);
    if (matches == 0) {
        return 0;
    }
    if (matches > 1) {
        return -1;
    }
    if (strlen(found) >= actual_cap) {
        return 0;
    }
    strcpy(actual, found);
    return 1;
#endif
}

int qs_vfs_init(QsVfs *v, const char *bundle_root, const char *data_root) {
    size_t n;
    if (v == NULL) {
        return QS_ERR_ARG;
    }
    memset(v, 0, sizeof *v);
    if (bundle_root != NULL) {
        n = strlen(bundle_root);
        while (n > 1u && bundle_root[n - 1u] == '/') {
            n--;
        }
        if (n >= sizeof v->bundle_root) {
            return QS_ERR_RANGE;
        }
        memcpy(v->bundle_root, bundle_root, n);
        v->bundle_root[n] = '\0';
    }
    if (data_root != NULL) {
        n = strlen(data_root);
        while (n > 1u && data_root[n - 1u] == '/') {
            n--;
        }
        if (n >= sizeof v->data_root) {
            return QS_ERR_RANGE;
        }
        memcpy(v->data_root, data_root, n);
        v->data_root[n] = '\0';
    }
    strcpy(v->cwd, "/");
    return QS_OK;
}

void qs_vfs_destroy(QsVfs *v) {
    uint32_t i;
    if (v == NULL) {
        return;
    }
    for (i = 0; i < v->file_count; i++) {
        free(v->files[i].path);
        free(v->files[i].data);
    }
    free(v->files);
    memset(v, 0, sizeof *v);
}

static int normalize_from(const char *base, const char *path, char *out,
                          size_t out_size) {
    size_t len = 1u;
    const char *sources[2];
    int si;
    if (out == NULL || out_size < 2u) {
        return QS_ERR_ARG;
    }
    if (path == NULL) {
        path = "";
    }
    if (strchr(path, '\\') != NULL) {
        return QS_ERR_RANGE;
    }
    {
        const unsigned char *p = (const unsigned char *)path;
        while (*p != 0u) {
            if (*p < 0x20u || *p == 0x7fu) {
                return QS_ERR_RANGE;
            }
            p++;
        }
    }
    out[0] = '/';
    out[1] = '\0';
    sources[0] = path[0] == '/' ? path : base;
    sources[1] = path[0] == '/' ? NULL : path;
    if (sources[0] == NULL || sources[0][0] == '\0') {
        sources[0] = "/";
    }
    for (si = 0; si < 2; si++) {
        const char *s = sources[si];
        if (s == NULL) {
            continue;
        }
        while (*s != '\0') {
            const char *start;
            size_t clen;
            while (*s == '/') {
                s++;
            }
            if (*s == '\0') {
                break;
            }
            start = s;
            while (*s != '\0' && *s != '/') {
                s++;
            }
            clen = (size_t)(s - start);
            if (clen == 1u && start[0] == '.') {
                continue;
            }
            if (clen == 2u && start[0] == '.' && start[1] == '.') {
                size_t cut;
                if (len <= 1u) {
                    return QS_ERR_RANGE;
                }
                cut = len;
                while (cut > 0u && out[cut - 1u] != '/') {
                    cut--;
                }
                if (cut == 0u) {
                    len = 1u;
                } else {
                    len = cut > 1u ? cut - 1u : 1u;
                }
                out[len] = '\0';
                continue;
            }
            if (len + 1u + clen + 1u > out_size) {
                return QS_ERR_RANGE;
            }
            if (len > 1u) {
                out[len++] = '/';
            }
            memcpy(out + len, start, clen);
            len += clen;
            out[len] = '\0';
        }
    }
    return QS_OK;
}

int qs_vfs_normalize_path(const char *cwd, const char *path, char *out,
                          size_t out_size) {
    char base[QS_VFS_PATH_MAX];
    if (cwd == NULL || cwd[0] != '/') {
        strcpy(base, "/");
    } else {
        int st = normalize_from("/", cwd, base, sizeof base);
        if (st != QS_OK) {
            return st;
        }
    }
    return normalize_from(base, path, out, out_size);
}

int qs_vfs_resolve_guest(QsVfs *v, const char *path, char *out,
                         size_t out_size) {
    int st;
    if (v == NULL) {
        return QS_ERR_ARG;
    }
    st = qs_vfs_normalize_path(v->cwd, path, out, out_size);
    if (st != QS_OK) {
        v->rejections++;
    }
    return st;
}

int qs_vfs_set_cwd(QsVfs *v, const char *path) {
    char norm[QS_VFS_PATH_MAX];
    int st;
    if (v == NULL) {
        return QS_ERR_ARG;
    }
    st = qs_vfs_normalize_path(v->cwd, path, norm, sizeof norm);
    if (st != QS_OK) {
        return st;
    }
    strcpy(v->cwd, norm);
    return QS_OK;
}

static int split_prefix(const char *guest_path, const char *prefix,
                        const char **rel_out) {
    size_t n = strlen(prefix);
    if (strcmp(guest_path, prefix) == 0) {
        *rel_out = "";
        return 1;
    }
    if (strncmp(guest_path, prefix, n) == 0 && guest_path[n] == '/') {
        *rel_out = guest_path + n + 1u;
        return 1;
    }
    return 0;
}

static int map_guest_roots(const QsVfs *v, const char *guest_path,
                           char *root_out, size_t root_cap, const char **rel_out,
                           int *writable) {
    const char *rel = NULL;
    const char *root = NULL;
    int rw = 0;
    if (split_prefix(guest_path, QS_VFS_BUNDLE_PREFIX, &rel)) {
        root = v->bundle_root;
        rw = 0;
    } else if (split_prefix(guest_path, "/var/mobile/Documents", &rel)) {
        root = v->data_root;
        rw = 1;
        if (root[0] != '\0') {
            int st = join_path(root_out, root_cap, root, "Documents");
            if (st != QS_OK) {
                return st;
            }
            if (rel[0] != '\0') {
                size_t rl = strlen(root_out);
                size_t sl = strlen(rel);
                if (rl + 1u + sl + 1u > root_cap) {
                    return QS_ERR_RANGE;
                }
                root_out[rl] = '/';
                memcpy(root_out + rl + 1u, rel, sl + 1u);
            }
            *rel_out = "";
            if (writable != NULL) {
                *writable = rw;
            }
            return QS_OK;
        }
    } else if (split_prefix(guest_path, "/var/mobile/Library", &rel)) {
        root = v->data_root;
        rw = 1;
        if (root[0] != '\0') {
            int st = join_path(root_out, root_cap, root, "Library");
            if (st == QS_OK && rel[0] != '\0') {
                size_t rl = strlen(root_out);
                size_t sl = strlen(rel);
                if (rl + 1u + sl + 1u > root_cap) {
                    return QS_ERR_RANGE;
                }
                root_out[rl] = '/';
                memcpy(root_out + rl + 1u, rel, sl + 1u);
            }
            *rel_out = "";
            if (st == QS_OK && writable != NULL) {
                *writable = rw;
            }
            return st;
        }
    } else if (split_prefix(guest_path, "/var/mobile/tmp", &rel) ||
               split_prefix(guest_path, "/tmp", &rel)) {
        root = v->data_root;
        rw = 1;
        if (root[0] != '\0') {
            int st = join_path(root_out, root_cap, root, "tmp");
            if (st == QS_OK && rel[0] != '\0') {
                size_t rl = strlen(root_out);
                size_t sl = strlen(rel);
                if (rl + 1u + sl + 1u > root_cap) {
                    return QS_ERR_RANGE;
                }
                root_out[rl] = '/';
                memcpy(root_out + rl + 1u, rel, sl + 1u);
            }
            *rel_out = "";
            if (st == QS_OK && writable != NULL) {
                *writable = rw;
            }
            return st;
        }
    }
    if (root == NULL || root[0] == '\0') {
        return QS_ERR_NOT_FOUND;
    }
    {
        int st = copy_string(root_out, root_cap, root);
        if (st != QS_OK) {
            return st;
        }
    }
    if (rel == NULL) {
        rel = "";
    }
    *rel_out = rel;
    if (writable != NULL) {
        *writable = rw;
    }
    return QS_OK;
}

int qs_vfs_map_guest(const QsVfs *v, const char *guest_path, char *host_out,
                     size_t host_size, int *writable) {
    char root[QS_VFS_PATH_MAX];
    const char *rel = "";
    int st;
    if (v == NULL || guest_path == NULL || host_out == NULL) {
        return QS_ERR_ARG;
    }
    st = map_guest_roots(v, guest_path, root, sizeof root, &rel, writable);
    if (st != QS_OK) {
        return st;
    }
    return join_path(host_out, host_size, root, rel);
}

int qs_vfs_resolve_host(QsVfs *v, const char *guest_path, char *host_out,
                        size_t host_size, int *writable, int *is_dir) {
    char norm[QS_VFS_PATH_MAX];
    char root[QS_VFS_PATH_MAX];
    char cur[QS_VFS_PATH_MAX];
    const char *rel = "";
    const char *p;
    int st;
    if (v == NULL || guest_path == NULL || host_out == NULL) {
        return QS_ERR_ARG;
    }
    st = qs_vfs_resolve_guest(v, guest_path, norm, sizeof norm);
    if (st != QS_OK) {
        return st;
    }
    st = map_guest_roots(v, norm, root, sizeof root, &rel, writable);
    if (st != QS_OK) {
        return st;
    }
    st = copy_string(cur, sizeof cur, root);
    if (st != QS_OK) {
        return st;
    }
    p = rel;
    while (*p != '\0') {
        const char *start;
        size_t clen;
        char comp[QS_VFS_PATH_MAX];
        char candidate[QS_VFS_PATH_MAX];
        while (*p == '/') {
            p++;
        }
        if (*p == '\0') {
            break;
        }
        start = p;
        while (*p != '\0' && *p != '/') {
            p++;
        }
        clen = (size_t)(p - start);
        if (clen >= sizeof comp) {
            return QS_ERR_RANGE;
        }
        memcpy(comp, start, clen);
        comp[clen] = '\0';
        st = join_path(candidate, sizeof candidate, cur, comp);
        if (st != QS_OK) {
            return st;
        }
        if (!path_exists(candidate)) {
            char actual[QS_VFS_PATH_MAX];
            int ci = find_ci_component(cur, comp, actual, sizeof actual);
            if (ci < 0) {
                v->ambiguities++;
                return QS_ERR_FORMAT;
            }
            if (ci == 0) {
                return QS_ERR_NOT_FOUND;
            }
            v->ci_hits++;
            st = join_path(candidate, sizeof candidate, cur, actual);
            if (st != QS_OK) {
                return st;
            }
            if (!path_exists(candidate)) {
                return QS_ERR_NOT_FOUND;
            }
        }
        st = copy_string(cur, sizeof cur, candidate);
        if (st != QS_OK) {
            return st;
        }
    }
    {
        int dir = 0;
        uint64_t size = 0;
        if (!vfs_host_stat(cur, &dir, &size)) {
            return QS_ERR_NOT_FOUND;
        }
        if (is_dir != NULL) {
            *is_dir = dir;
        }
    }
    if (strlen(cur) >= host_size) {
        return QS_ERR_RANGE;
    }
    strcpy(host_out, cur);
    v->host_hits++;
    return QS_OK;
}

/* ---- synthetic memory layer ------------------------------------------- */

static QsVfsFile *mem_find(const QsVfs *v, const char *path) {
    uint32_t i;
    if (v == NULL) {
        return NULL;
    }
    for (i = 0; i < v->file_count; i++) {
        if (strcmp(v->files[i].path, path) == 0) {
            return &v->files[i];
        }
    }
    return NULL;
}

static QsVfsFile *mem_ensure(QsVfs *v, const char *path) {
    QsVfsFile *f = mem_find(v, path);
    if (f != NULL) {
        return f;
    }
    if (v->file_count == v->file_cap) {
        uint32_t cap = v->file_cap == 0u ? 16u : v->file_cap * 2u;
        QsVfsFile *p;
        if (cap < v->file_cap) {
            return NULL;
        }
        p = (QsVfsFile *)realloc(v->files, (size_t)cap * sizeof *p);
        if (p == NULL) {
            return NULL;
        }
        v->files = p;
        v->file_cap = cap;
    }
    f = &v->files[v->file_count];
    memset(f, 0, sizeof *f);
    f->path = (char *)malloc(strlen(path) + 1u);
    if (f->path == NULL) {
        return NULL;
    }
    strcpy(f->path, path);
    v->file_count++;
    return f;
}

int qs_vfs_mem_write(QsVfs *v, const char *guest_path, const uint8_t *data,
                     uint32_t size) {
    char norm[QS_VFS_PATH_MAX];
    QsVfsFile *f;
    int st;
    if (v == NULL || guest_path == NULL || (size > 0u && data == NULL)) {
        return QS_ERR_ARG;
    }
    st = qs_vfs_resolve_guest(v, guest_path, norm, sizeof norm);
    if (st != QS_OK) {
        return st;
    }
    if (strcmp(norm, "/") == 0) {
        return QS_ERR_ARG;
    }
    f = mem_ensure(v, norm);
    if (f == NULL) {
        return QS_ERR_NOMEM;
    }
    if (size > f->cap) {
        uint8_t *p = (uint8_t *)realloc(f->data, size);
        if (p == NULL) {
            return QS_ERR_NOMEM;
        }
        f->data = p;
        f->cap = size;
    }
    if (size > 0u) {
        memcpy(f->data, data, size);
    }
    f->size = size;
    f->is_dir = 0;
    if (getenv("QS_TRACE_VFS_WRITE") != NULL) {
        fprintf(stderr, "QS_VFS_WRITE path=%s size=%u\n", norm, size);
    }
    return QS_OK;
}

int qs_vfs_mem_mkdir(QsVfs *v, const char *guest_path) {
    char norm[QS_VFS_PATH_MAX];
    QsVfsFile *f;
    int st;
    if (v == NULL || guest_path == NULL) {
        return QS_ERR_ARG;
    }
    st = qs_vfs_resolve_guest(v, guest_path, norm, sizeof norm);
    if (st != QS_OK) {
        return st;
    }
    if (strcmp(norm, "/") == 0) {
        return QS_OK;
    }
    f = mem_ensure(v, norm);
    if (f == NULL) {
        return QS_ERR_NOMEM;
    }
    if (f->size != 0u && !f->is_dir) {
        return QS_ERR_ARG;
    }
    f->is_dir = 1;
    return QS_OK;
}

static int vfs_mkdir_one(const char *path) {
#if defined(_WIN32)
    if (_mkdir(path) == 0) {
        return 0;
    }
#else
    if (mkdir(path, 0700) == 0) {
        return 0;
    }
#endif
    return (errno == EEXIST && path_exists(path)) ? 0 : -1;
}

static int vfs_ensure_parent_dirs(const char *host_path) {
    char dir[QS_VFS_PATH_MAX];
    size_t i, n;
    if (host_path == NULL) {
        return QS_ERR_ARG;
    }
    n = strlen(host_path);
    if (n >= sizeof dir) {
        return QS_ERR_RANGE;
    }
    memcpy(dir, host_path, n + 1u);
    while (n > 1u && dir[n - 1u] != '/' && dir[n - 1u] != '\\') {
        n--;
    }
    if (n <= 1u) {
        return QS_OK;
    }
    dir[n] = '\0';
    for (i = 1u; i < n; i++) {
        if (dir[i] == '/' || dir[i] == '\\') {
            char saved;
            if (i == 2u && dir[1] == ':') {
                continue;
            }
            saved = dir[i];
            dir[i] = '\0';
            if (dir[0] != '\0' && vfs_mkdir_one(dir) != 0) {
                return QS_ERR_FORMAT;
            }
            dir[i] = saved;
        }
    }
    while (n > 1u && (dir[n - 1u] == '/' || dir[n - 1u] == '\\')) {
        dir[--n] = '\0';
    }
    if (dir[0] != '\0' && vfs_mkdir_one(dir) != 0) {
        return QS_ERR_FORMAT;
    }
    return QS_OK;
}

int qs_vfs_export_memory(QsVfs *v, uint32_t *exported_out,
                         uint32_t *skipped_out) {
    uint32_t i, exported = 0u, skipped = 0u;
    int result = QS_OK;
    if (v == NULL) {
        return QS_ERR_ARG;
    }
    for (i = 0u; i < v->file_count; i++) {
        const QsVfsFile *f = &v->files[i];
        char host[QS_VFS_PATH_MAX];
        int writable = 0;
        int st;
        FILE *fp;
        if (f->is_dir) {
            continue;
        }
        st = qs_vfs_map_guest(v, f->path, host, sizeof host, &writable);
        if (st != QS_OK || !writable) {
            skipped++;
            continue;
        }
        st = vfs_ensure_parent_dirs(host);
        if (st != QS_OK) {
            result = st;
            continue;
        }
        fp = fopen(host, "wb");
        if (fp == NULL) {
            result = QS_ERR_FORMAT;
            continue;
        }
        if (f->size > 0u && fwrite(f->data, 1u, f->size, fp) != f->size) {
            result = QS_ERR_FORMAT;
        }
        if (fclose(fp) != 0) {
            result = QS_ERR_FORMAT;
        }
        exported++;
    }
    if (exported_out != NULL) {
        *exported_out = exported;
    }
    if (skipped_out != NULL) {
        *skipped_out = skipped;
    }
    return result;
}

int qs_vfs_mem_read(QsVfs *v, const char *guest_path, uint8_t *out,
                    uint32_t size, uint32_t *size_out) {
    char norm[QS_VFS_PATH_MAX];
    QsVfsFile *f;
    int st;
    if (v == NULL || guest_path == NULL) {
        return QS_ERR_ARG;
    }
    st = qs_vfs_resolve_guest(v, guest_path, norm, sizeof norm);
    if (st != QS_OK) {
        return st;
    }
    f = mem_find(v, norm);
    if (f == NULL || f->is_dir) {
        return QS_ERR_NOT_FOUND;
    }
    if (size_out != NULL) {
        *size_out = f->size;
    }
    if (out == NULL) {
        return QS_OK;
    }
    if (size < f->size) {
        return QS_ERR_RANGE;
    }
    if (f->size > 0u) {
        memcpy(out, f->data, f->size);
    }
    v->memory_hits++;
    return QS_OK;
}

int qs_vfs_mem_stat(const QsVfs *v, const char *guest_path, uint32_t *size,
                    int *is_dir) {
    char norm[QS_VFS_PATH_MAX];
    QsVfsFile *f;
    int st;
    if (v == NULL || guest_path == NULL) {
        return QS_ERR_ARG;
    }
    st = qs_vfs_normalize_path(v->cwd, guest_path, norm, sizeof norm);
    if (st != QS_OK) {
        return st;
    }
    f = mem_find(v, norm);
    if (f == NULL) {
        return QS_ERR_NOT_FOUND;
    }
    if (size != NULL) {
        *size = f->size;
    }
    if (is_dir != NULL) {
        *is_dir = f->is_dir;
    }
    return QS_OK;
}

int qs_vfs_mem_remove(QsVfs *v, const char *guest_path) {
    char norm[QS_VFS_PATH_MAX];
    uint32_t i;
    int st;
    if (v == NULL || guest_path == NULL) {
        return QS_ERR_ARG;
    }
    st = qs_vfs_resolve_guest(v, guest_path, norm, sizeof norm);
    if (st != QS_OK) {
        return st;
    }
    for (i = 0; i < v->file_count; i++) {
        if (strcmp(v->files[i].path, norm) == 0) {
            free(v->files[i].path);
            free(v->files[i].data);
            memmove(&v->files[i], &v->files[i + 1u],
                    (size_t)(v->file_count - i - 1u) * sizeof *v->files);
            v->file_count--;
            return QS_OK;
        }
    }
    return QS_ERR_NOT_FOUND;
}

/* ---- unified operations ------------------------------------------------ */

int qs_vfs_read(QsVfs *v, const char *guest_path, uint8_t **data_out,
                uint32_t *size_out) {
    char norm[QS_VFS_PATH_MAX];
    QsVfsFile *f;
    char host[QS_VFS_PATH_MAX];
    uint32_t size = 0;
    int writable = 0, is_dir = 0;
    int st;
    FILE *fp;
    uint8_t *buf;
    if (v == NULL || guest_path == NULL || data_out == NULL) {
        return QS_ERR_ARG;
    }
    *data_out = NULL;
    if (size_out != NULL) {
        *size_out = 0u;
    }
    st = qs_vfs_resolve_guest(v, guest_path, norm, sizeof norm);
    if (st != QS_OK) {
        return st;
    }
    f = mem_find(v, norm);
    if (f != NULL) {
        if (f->is_dir) {
            return QS_ERR_ARG;
        }
        buf = (uint8_t *)malloc(f->size > 0u ? f->size : 1u);
        if (buf == NULL) {
            return QS_ERR_NOMEM;
        }
        if (f->size > 0u) {
            memcpy(buf, f->data, f->size);
        }
        *data_out = buf;
        if (size_out != NULL) {
            *size_out = f->size;
        }
        v->memory_hits++;
        return QS_OK;
    }
    st = qs_vfs_resolve_host(v, guest_path, host, sizeof host, &writable,
                             &is_dir);
    if (st != QS_OK) {
        if (getenv("QS_TRACE_VFS") != NULL) {
            fprintf(stderr, "QS_VFS_FAIL read_resolve path=%s st=%d\n",
                    guest_path, st);
        }
        return st;
    }
    if (is_dir) {
        return QS_ERR_ARG;
    }
    fp = fopen(host, "rb");
    if (fp == NULL) {
        if (getenv("QS_TRACE_VFS") != NULL) {
            fprintf(stderr, "QS_VFS_FAIL read_fopen path=%s host=%s\n",
                    guest_path, host);
        }
        return QS_ERR_NOT_FOUND;
    }
    if (getenv("QS_TRACE_VFS") != NULL) {
        fprintf(stderr, "QS_VFS_READ path=%s host=%s\n", guest_path, host);
    }
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return QS_ERR_FORMAT;
    }
    {
        long sz = ftell(fp);
        if (sz < 0 || (uint64_t)sz > 0x7FFFFFFFULL) {
            fclose(fp);
            return QS_ERR_RANGE;
        }
        size = (uint32_t)sz;
        rewind(fp);
    }
    buf = (uint8_t *)malloc(size > 0u ? size : 1u);
    if (buf == NULL) {
        fclose(fp);
        return QS_ERR_NOMEM;
    }
    if (size > 0u && fread(buf, 1u, size, fp) != size) {
        free(buf);
        fclose(fp);
        return QS_ERR_FORMAT;
    }
    fclose(fp);
    *data_out = buf;
    if (size_out != NULL) {
        *size_out = size;
    }
    return QS_OK;
}

int qs_vfs_stat(QsVfs *v, const char *guest_path, uint32_t *size,
                int *is_dir) {
    char norm[QS_VFS_PATH_MAX];
    QsVfsFile *f;
    char host[QS_VFS_PATH_MAX];
    uint64_t host_size = 0;
    int writable = 0, host_dir = 0;
    int st;
    if (v == NULL || guest_path == NULL) {
        return QS_ERR_ARG;
    }
    st = qs_vfs_resolve_guest(v, guest_path, norm, sizeof norm);
    if (st != QS_OK) {
        return st;
    }
    f = mem_find(v, norm);
    if (f != NULL) {
        if (size != NULL) {
            *size = f->size;
        }
        if (is_dir != NULL) {
            *is_dir = f->is_dir;
        }
        return QS_OK;
    }
    st = qs_vfs_resolve_host(v, guest_path, host, sizeof host, &writable,
                             &host_dir);
    if (st != QS_OK) {
        if (getenv("QS_TRACE_VFS") != NULL) {
            fprintf(stderr, "QS_VFS_FAIL stat path=%s st=%d\n", guest_path, st);
        }
        return st;
    }
    (void)vfs_host_stat(host, &host_dir, &host_size);
    if (size != NULL) {
        *size = (uint32_t)host_size;
    }
    if (is_dir != NULL) {
        *is_dir = host_dir;
    }
    return QS_OK;
}

typedef struct QsVfsSeen {
    char **names;
    uint32_t count;
    uint32_t cap;
} QsVfsSeen;

static int seen_add(QsVfsSeen *seen, const char *name) {
    uint32_t i;
    char **p;
    for (i = 0; i < seen->count; i++) {
        if (strcmp(seen->names[i], name) == 0) {
            return 0;
        }
    }
    if (seen->count == seen->cap) {
        uint32_t cap = seen->cap == 0u ? 16u : seen->cap * 2u;
        p = (char **)realloc(seen->names, (size_t)cap * sizeof *p);
        if (p == NULL) {
            return QS_ERR_NOMEM;
        }
        seen->names = p;
        seen->cap = cap;
    }
    seen->names[seen->count] = (char *)malloc(strlen(name) + 1u);
    if (seen->names[seen->count] == NULL) {
        return QS_ERR_NOMEM;
    }
    strcpy(seen->names[seen->count], name);
    seen->count++;
    return 1;
}

static void seen_free(QsVfsSeen *seen) {
    uint32_t i;
    for (i = 0; i < seen->count; i++) {
        free(seen->names[i]);
    }
    free(seen->names);
}

int qs_vfs_listdir(QsVfs *v, const char *guest_path, QsVfsDirFn fn,
                   void *user) {
    char norm[QS_VFS_PATH_MAX];
    char prefix[QS_VFS_PATH_MAX];
    char host[QS_VFS_PATH_MAX];
    size_t plen;
    uint32_t i;
    int writable = 0, is_dir = 0;
    int st, stop = 0;
    QsVfsSeen seen;
    if (v == NULL || guest_path == NULL || fn == NULL) {
        return QS_ERR_ARG;
    }
    st = qs_vfs_resolve_guest(v, guest_path, norm, sizeof norm);
    if (st != QS_OK) {
        return st;
    }
    memset(&seen, 0, sizeof seen);
    if (strcmp(norm, "/") == 0) {
        plen = 1u;
        prefix[0] = '/';
        prefix[1] = '\0';
    } else {
        plen = strlen(norm);
        if (plen + 2u > sizeof prefix) {
            return QS_ERR_RANGE;
        }
        memcpy(prefix, norm, plen);
        prefix[plen] = '/';
        prefix[plen + 1u] = '\0';
        plen++;
    }
    for (i = 0; i < v->file_count && !stop; i++) {
        const char *fp = v->files[i].path;
        if (strncmp(fp, prefix, plen) != 0) {
            continue;
        }
        {
            const char *rest = fp + plen;
            const char *slash;
            char name[QS_VFS_PATH_MAX];
            size_t nlen;
            int child_dir;
            if (rest[0] == '\0') {
                continue;
            }
            slash = strchr(rest, '/');
            nlen = slash != NULL ? (size_t)(slash - rest) : strlen(rest);
            if (nlen >= sizeof name) {
                continue;
            }
            memcpy(name, rest, nlen);
            name[nlen] = '\0';
            child_dir = slash != NULL || v->files[i].is_dir;
            {
                int added = seen_add(&seen, name);
                if (added < 0) {
                    seen_free(&seen);
                    return added;
                }
                if (added > 0) {
                    stop = fn(user, name, (uint32_t)nlen, child_dir) != 0;
                }
            }
        }
    }
    st = qs_vfs_resolve_host(v, guest_path, host, sizeof host, &writable,
                             &is_dir);
    if (st != QS_OK && st != QS_ERR_NOT_FOUND) {
        seen_free(&seen);
        return st;
    }
    if (st == QS_OK) {
        if (!is_dir) {
            seen_free(&seen);
            return QS_ERR_ARG;
        }
#if defined(_WIN32)
        {
            char pattern[QS_VFS_PATH_MAX];
            struct _finddata_t fd;
            intptr_t handle;
            if (join_path(pattern, sizeof pattern, host, "*") == QS_OK) {
                handle = _findfirst(pattern, &fd);
                if (handle != -1) {
                    do {
                        char full[QS_VFS_PATH_MAX];
                        int child_dir = 0;
                        int added;
                        if (strcmp(fd.name, ".") == 0 ||
                            strcmp(fd.name, "..") == 0) {
                            continue;
                        }
                        added = seen_add(&seen, fd.name);
                        if (added < 0) {
                            _findclose(handle);
                            seen_free(&seen);
                            return added;
                        }
                        if (added == 0) {
                            continue;
                        }
                        child_dir = (fd.attrib & _A_SUBDIR) != 0 ? 1 : 0;
                        if (join_path(full, sizeof full, host, fd.name) ==
                            QS_OK) {
                            (void)vfs_host_stat(full, &child_dir, NULL);
                        }
                        stop = fn(user, fd.name,
                                  (uint32_t)strlen(fd.name),
                                  child_dir) != 0;
                    } while (!stop && _findnext(handle, &fd) == 0);
                    _findclose(handle);
                }
            }
        }
#else
        {
            DIR *d = opendir(host);
            struct dirent *ent;
            if (d != NULL) {
                while (!stop && (ent = readdir(d)) != NULL) {
                    char full[QS_VFS_PATH_MAX];
                    int child_dir = 0;
                    int added;
                    if (strcmp(ent->d_name, ".") == 0 ||
                        strcmp(ent->d_name, "..") == 0) {
                        continue;
                    }
                    added = seen_add(&seen, ent->d_name);
                    if (added < 0) {
                        closedir(d);
                        seen_free(&seen);
                        return added;
                    }
                    if (added == 0) {
                        continue;
                    }
                    if (join_path(full, sizeof full, host, ent->d_name) ==
                        QS_OK) {
                        (void)vfs_host_stat(full, &child_dir, NULL);
                    }
                    stop = fn(user, ent->d_name,
                              (uint32_t)strlen(ent->d_name),
                              child_dir) != 0;
                }
                closedir(d);
            }
        }
#endif
    }
    seen_free(&seen);
    return QS_OK;
}
