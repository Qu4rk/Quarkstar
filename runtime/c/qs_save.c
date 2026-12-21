/* Quarkstar save manager (C runtime, Phase 6 / A8).
 * Original code; no game data. */
#include "qs_save.h"

#include "qs_loader.h"
#include "qs_vfs.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#if defined(_WIN32)
#include <direct.h>
#include <io.h>
#else
#include <unistd.h>
#endif

#define QS_SAVE_HEADER_BYTES 20u
static const uint8_t k_magic[8] = {'Q', 'S', 'S', 'A', 'V', 'E', '0', '1'};

static uint32_t crc32_bytes(const uint8_t *data, uint32_t len) {
    uint32_t crc = 0xFFFFFFFFu;
    uint32_t i;
    for (i = 0u; i < len; i++) {
        uint32_t j;
        crc ^= data[i];
        for (j = 0u; j < 8u; j++) {
            uint32_t mask = (uint32_t)-(int32_t)(crc & 1u);
            crc = (crc >> 1) ^ (0xEDB88320u & mask);
        }
    }
    return ~crc;
}

static void save_set_error(QsSaveManager *sm, const char *msg) {
    if (sm != NULL) {
        snprintf(sm->last_error, sizeof sm->last_error, "%s", msg);
    }
}

static int save_mkdir(const char *path) {
#if defined(_WIN32)
    int rc = _mkdir(path);
#else
    int rc = mkdir(path, 0700);
#endif
    if (rc == 0 || errno == EEXIST) {
        return QS_OK;
    }
    return QS_SAVE_ERR_IO;
}

static void save_sync(FILE *fp) {
    (void)fflush(fp);
#if defined(_WIN32)
    (void)_commit(_fileno(fp));
#else
    (void)fsync(fileno(fp));
#endif
}

static uint32_t load32_le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void store32_le(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

int qs_save_slot_path(const QsSaveManager *sm, uint32_t slot,
                      uint32_t backup_index, char *out, uint32_t out_cap) {
    int n;
    if (sm == NULL || out == NULL || out_cap == 0u ||
        slot >= QS_SAVE_MAX_SLOTS || backup_index > QS_SAVE_MAX_BACKUPS) {
        return QS_ERR_ARG;
    }
    if (backup_index == 0u) {
        n = snprintf(out, out_cap, "%s/slot_%u.sav", sm->root,
                     (unsigned)slot);
    } else {
        n = snprintf(out, out_cap, "%s/slot_%u.sav.bak.%u", sm->root,
                     (unsigned)slot, (unsigned)backup_index);
    }
    if (n < 0 || (uint32_t)n >= out_cap) {
        out[0] = '\0';
        return QS_ERR_RANGE;
    }
    return QS_OK;
}

int qs_save_init(QsSaveManager *sm, const char *root, uint32_t max_backups) {
    size_t n;
    if (sm == NULL || root == NULL || root[0] == '\0') {
        return QS_ERR_ARG;
    }
    memset(sm, 0, sizeof *sm);
    n = strlen(root);
    if (n >= sizeof sm->root) {
        return QS_ERR_RANGE;
    }
    memcpy(sm->root, root, n + 1u);
    while (n > 1u && (sm->root[n - 1u] == '/' || sm->root[n - 1u] == '\\')) {
        sm->root[n - 1u] = '\0';
        n--;
    }
    if (max_backups > QS_SAVE_MAX_BACKUPS) {
        max_backups = QS_SAVE_MAX_BACKUPS;
    }
    sm->max_backups = max_backups;
    if (save_mkdir(sm->root) != QS_OK) {
        save_set_error(sm, "cannot create save directory");
        return QS_SAVE_ERR_IO;
    }
    sm->initialized = 1;
    return QS_OK;
}

void qs_save_destroy(QsSaveManager *sm) {
    if (sm != NULL) {
        memset(sm, 0, sizeof *sm);
    }
}

static int validate_slot_arg(const QsSaveManager *sm, uint32_t slot) {
    if (sm == NULL || !sm->initialized) {
        return QS_ERR_ARG;
    }
    if (slot >= QS_SAVE_MAX_SLOTS) {
        return QS_ERR_RANGE;
    }
    return QS_OK;
}

/* Read and validate one container file into malloc'd payload. */
static int load_container(const char *path, uint8_t **payload_out,
                          uint32_t *len_out, int *missing_out) {
    FILE *fp;
    uint8_t hdr[QS_SAVE_HEADER_BYTES];
    uint32_t len, crc, actual;
    uint8_t *buf;
    long size;

    if (missing_out != NULL) {
        *missing_out = 0;
    }
    *payload_out = NULL;
    *len_out = 0u;
    fp = fopen(path, "rb");
    if (fp == NULL) {
        if (missing_out != NULL) {
            *missing_out = 1;
        }
        return QS_ERR_NOT_FOUND;
    }
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return QS_ERR_FORMAT;
    }
    size = ftell(fp);
    if (size < (long)QS_SAVE_HEADER_BYTES ||
        size > (long)(QS_SAVE_HEADER_BYTES + QS_SAVE_MAX_PAYLOAD)) {
        fclose(fp);
        return QS_ERR_FORMAT;
    }
    if (fseek(fp, 0, SEEK_SET) != 0) {
        fclose(fp);
        return QS_ERR_FORMAT;
    }
    if (fread(hdr, 1u, sizeof hdr, fp) != sizeof hdr) {
        fclose(fp);
        return QS_ERR_FORMAT;
    }
    if (memcmp(hdr, k_magic, sizeof k_magic) != 0 ||
        load32_le(hdr + 8u) != 1u) {
        fclose(fp);
        return QS_ERR_FORMAT;
    }
    len = load32_le(hdr + 12u);
    crc = load32_le(hdr + 16u);
    if (len > QS_SAVE_MAX_PAYLOAD ||
        (long)len != size - (long)QS_SAVE_HEADER_BYTES) {
        fclose(fp);
        return QS_ERR_FORMAT;
    }
    if (len == 0u) {
        actual = 0u;
        if (crc32_bytes(NULL, 0u) != crc) {
            fclose(fp);
            return QS_ERR_FORMAT;
        }
        fclose(fp);
        return QS_OK;
    }
    buf = (uint8_t *)malloc(len);
    if (buf == NULL) {
        fclose(fp);
        return QS_ERR_NOMEM;
    }
    actual = (uint32_t)fread(buf, 1u, len, fp);
    fclose(fp);
    if (actual != len || crc32_bytes(buf, len) != crc) {
        free(buf);
        return QS_ERR_FORMAT;
    }
    *payload_out = buf;
    *len_out = len;
    return QS_OK;
}

static int write_container(const char *path, const uint8_t *data,
                           uint32_t len) {
    char tmp[QS_SAVE_PATH_MAX + 16u];
    uint8_t hdr[QS_SAVE_HEADER_BYTES];
    FILE *fp;
    int n;

    n = snprintf(tmp, sizeof tmp, "%s.tmp", path);
    if (n < 0 || (size_t)n >= sizeof tmp) {
        return QS_ERR_RANGE;
    }
    memcpy(hdr, k_magic, sizeof k_magic);
    store32_le(hdr + 8u, 1u);
    store32_le(hdr + 12u, len);
    store32_le(hdr + 16u, crc32_bytes(data, len));
    fp = fopen(tmp, "wb");
    if (fp == NULL) {
        return QS_SAVE_ERR_IO;
    }
    if (fwrite(hdr, 1u, sizeof hdr, fp) != sizeof hdr ||
        (len > 0u && fwrite(data, 1u, len, fp) != len)) {
        fclose(fp);
        (void)remove(tmp);
        return QS_SAVE_ERR_IO;
    }
    save_sync(fp);
    if (fclose(fp) != 0) {
        (void)remove(tmp);
        return QS_SAVE_ERR_IO;
    }
#if defined(_WIN32)
    (void)remove(path);
#endif
    if (rename(tmp, path) != 0) {
        (void)remove(tmp);
        return QS_SAVE_ERR_IO;
    }
    return QS_OK;
}

static int rotate_backups(QsSaveManager *sm, uint32_t slot, const char *primary) {
    uint32_t k;
    char from[QS_SAVE_PATH_MAX], to[QS_SAVE_PATH_MAX];
    if (sm->max_backups == 0u) {
        return QS_OK;
    }
    for (k = sm->max_backups; k >= 2u; k--) {
        if (qs_save_slot_path(sm, slot, k - 1u, from, sizeof from) != QS_OK ||
            qs_save_slot_path(sm, slot, k, to, sizeof to) != QS_OK) {
            return QS_ERR_RANGE;
        }
        (void)remove(to);
        (void)rename(from, to);
    }
    if (qs_save_slot_path(sm, slot, 1u, to, sizeof to) != QS_OK) {
        return QS_ERR_RANGE;
    }
    (void)remove(to);
    (void)rename(primary, to);
    return QS_OK;
}

int qs_save_write(QsSaveManager *sm, uint32_t slot, const uint8_t *data,
                  uint32_t len) {
    char primary[QS_SAVE_PATH_MAX];
    int st, missing = 0;
    uint8_t *old = NULL;
    uint32_t old_len = 0u;

    st = validate_slot_arg(sm, slot);
    if (st != QS_OK) {
        return st;
    }
    if ((data == NULL && len > 0u) || len > QS_SAVE_MAX_PAYLOAD) {
        return QS_ERR_ARG;
    }
    if (qs_save_slot_path(sm, slot, 0u, primary, sizeof primary) != QS_OK) {
        return QS_ERR_RANGE;
    }
    /* Only rotate a valid existing primary so a corrupt primary never
     * overwrites good backups. */
    st = load_container(primary, &old, &old_len, &missing);
    if (st == QS_OK) {
        free(old);
        st = rotate_backups(sm, slot, primary);
        if (st != QS_OK) {
            return st;
        }
    } else if (st == QS_ERR_FORMAT) {
        (void)remove(primary);
    }
    st = write_container(primary, data, len);
    if (st != QS_OK) {
        save_set_error(sm, "write failed");
        return st;
    }
    sm->writes++;
    return QS_OK;
}

static int read_slot_internal(QsSaveManager *sm, uint32_t slot,
                              uint8_t **data_out, uint32_t *len_out) {
    char path[QS_SAVE_PATH_MAX];
    int missing = 0, st;
    uint32_t b;

    if (qs_save_slot_path(sm, slot, 0u, path, sizeof path) != QS_OK) {
        return QS_ERR_RANGE;
    }
    st = load_container(path, data_out, len_out, &missing);
    if (st == QS_OK) {
        sm->reads++;
        return QS_OK;
    }
    if (st == QS_ERR_FORMAT) {
        sm->corrupt_primary++;
    }
    for (b = 1u; b <= sm->max_backups; b++) {
        if (qs_save_slot_path(sm, slot, b, path, sizeof path) != QS_OK) {
            continue;
        }
        st = load_container(path, data_out, len_out, NULL);
        if (st == QS_OK) {
            sm->backup_restores++;
            sm->reads++;
            return QS_OK;
        }
        if (st == QS_ERR_NOMEM) {
            return st;
        }
    }
    save_set_error(sm, missing != 0 ? "slot not found" : "slot corrupt");
    return missing != 0 ? QS_ERR_NOT_FOUND : QS_ERR_FORMAT;
}

int qs_save_read(QsSaveManager *sm, uint32_t slot, uint8_t **data_out,
                 uint32_t *len_out) {
    int st = validate_slot_arg(sm, slot);
    if (st != QS_OK) {
        return st;
    }
    if (data_out == NULL || len_out == NULL) {
        return QS_ERR_ARG;
    }
    return read_slot_internal(sm, slot, data_out, len_out);
}

int qs_save_slot_exists(QsSaveManager *sm, uint32_t slot, int *exists_out) {
    char path[QS_SAVE_PATH_MAX];
    struct stat st;
    int st_rc = validate_slot_arg(sm, slot);
    if (st_rc != QS_OK) {
        return st_rc;
    }
    if (exists_out == NULL) {
        return QS_ERR_ARG;
    }
    if (qs_save_slot_path(sm, slot, 0u, path, sizeof path) != QS_OK) {
        return QS_ERR_RANGE;
    }
    *exists_out = stat(path, &st) == 0 ? 1 : 0;
    return QS_OK;
}

int qs_save_list(QsSaveManager *sm, uint32_t *slots, uint32_t cap,
                 uint32_t *count_out) {
    uint32_t i, n = 0u;
    if (sm == NULL || !sm->initialized || count_out == NULL) {
        return QS_ERR_ARG;
    }
    for (i = 0u; i < QS_SAVE_MAX_SLOTS; i++) {
        int exists = 0;
        if (qs_save_slot_exists(sm, i, &exists) == QS_OK && exists) {
            if (slots != NULL && n < cap) {
                slots[n] = i;
            }
            n++;
        }
    }
    *count_out = n;
    if (slots != NULL && cap < n) {
        return QS_ERR_RANGE;
    }
    return QS_OK;
}

int qs_save_delete(QsSaveManager *sm, uint32_t slot) {
    char path[QS_SAVE_PATH_MAX];
    uint32_t b;
    int st = validate_slot_arg(sm, slot);
    if (st != QS_OK) {
        return st;
    }
    if (qs_save_slot_path(sm, slot, 0u, path, sizeof path) != QS_OK) {
        return QS_ERR_RANGE;
    }
    (void)remove(path);
    for (b = 1u; b <= QS_SAVE_MAX_BACKUPS; b++) {
        if (qs_save_slot_path(sm, slot, b, path, sizeof path) != QS_OK) {
            continue;
        }
        (void)remove(path);
    }
    sm->deletes++;
    return QS_OK;
}

int qs_save_restore_backup(QsSaveManager *sm, uint32_t slot,
                           uint32_t backup_index) {
    char path[QS_SAVE_PATH_MAX];
    uint8_t *data = NULL;
    uint32_t len = 0u;
    int st = validate_slot_arg(sm, slot);
    if (st != QS_OK) {
        return st;
    }
    if (backup_index == 0u || backup_index > sm->max_backups ||
        backup_index > QS_SAVE_MAX_BACKUPS) {
        return QS_ERR_RANGE;
    }
    if (qs_save_slot_path(sm, slot, backup_index, path, sizeof path) != QS_OK) {
        return QS_ERR_RANGE;
    }
    st = load_container(path, &data, &len, NULL);
    if (st != QS_OK) {
        save_set_error(sm, "backup missing or corrupt");
        return st;
    }
    {
        char primary[QS_SAVE_PATH_MAX];
        if (qs_save_slot_path(sm, slot, 0u, primary, sizeof primary) != QS_OK) {
            free(data);
            return QS_ERR_RANGE;
        }
        st = write_container(primary, data, len);
    }
    free(data);
    if (st != QS_OK) {
        save_set_error(sm, "restore failed");
        return st;
    }
    sm->restores++;
    return QS_OK;
}

int qs_save_export(QsSaveManager *sm, uint32_t slot, uint8_t **data_out,
                   uint32_t *len_out) {
    int st = validate_slot_arg(sm, slot);
    if (st != QS_OK) {
        return st;
    }
    if (data_out == NULL || len_out == NULL) {
        return QS_ERR_ARG;
    }
    st = read_slot_internal(sm, slot, data_out, len_out);
    if (st == QS_OK) {
        sm->exports++;
    }
    return st;
}

int qs_save_import(QsSaveManager *sm, uint32_t slot, const uint8_t *data,
                   uint32_t len) {
    int st = validate_slot_arg(sm, slot);
    if (st != QS_OK) {
        return st;
    }
    if (data == NULL && len > 0u) {
        return QS_ERR_ARG;
    }
    st = qs_save_write(sm, slot, data, len);
    if (st == QS_OK) {
        sm->imports++;
    }
    return st;
}

int qs_save_reset(QsSaveManager *sm) {
    uint32_t slot, b;
    char path[QS_SAVE_PATH_MAX];
    if (sm == NULL || !sm->initialized) {
        return QS_ERR_ARG;
    }
    for (slot = 0u; slot < QS_SAVE_MAX_SLOTS; slot++) {
        if (qs_save_slot_path(sm, slot, 0u, path, sizeof path) == QS_OK) {
            (void)remove(path);
        }
        for (b = 1u; b <= QS_SAVE_MAX_BACKUPS; b++) {
            if (qs_save_slot_path(sm, slot, b, path, sizeof path) == QS_OK) {
                (void)remove(path);
            }
        }
    }
    sm->resets++;
    return QS_OK;
}

int qs_save_export_to_vfs(QsSaveManager *sm, uint32_t slot,
                          struct QsVfs *vfs, const char *guest_path) {
    uint8_t *data = NULL;
    uint32_t len = 0u;
    int st;
    if (sm == NULL || !sm->initialized || vfs == NULL || guest_path == NULL ||
        guest_path[0] == '\0') {
        return QS_ERR_ARG;
    }
    st = qs_save_export(sm, slot, &data, &len);
    if (st != QS_OK) {
        return st;
    }
    st = qs_vfs_mem_write(vfs, guest_path, data, len);
    free(data);
    return st;
}

int qs_save_import_from_vfs(QsSaveManager *sm, uint32_t slot,
                            struct QsVfs *vfs, const char *guest_path) {
    uint8_t *data = NULL;
    uint32_t len = 0u;
    int st;
    if (sm == NULL || !sm->initialized || vfs == NULL || guest_path == NULL ||
        guest_path[0] == '\0') {
        return QS_ERR_ARG;
    }
    st = qs_vfs_read(vfs, guest_path, &data, &len);
    if (st != QS_OK) {
        return st;
    }
    st = qs_save_import(sm, slot, data, len);
    free(data);
    return st;
}
