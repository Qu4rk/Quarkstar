/* Quarkstar save manager (C runtime, Phase 6 / A8).
 * Original code; no game data. Per-profile multi-slot local saves with a
 * versioned container header and CRC32 integrity check, atomic
 * temp+flush+fsync+rename writes, rotating backups, corrupt-primary recovery
 * from the newest valid backup, export/import and reset. Save payloads are
 * opaque bytes (the original serialization format is preserved byte-for-byte).
 */
#ifndef QS_SAVE_H
#define QS_SAVE_H

#include <stdint.h>

#define QS_SAVE_MAX_SLOTS 16u
#define QS_SAVE_MAX_BACKUPS 16u
#define QS_SAVE_PATH_MAX 512u
#define QS_SAVE_MAX_PAYLOAD (16u << 20)
#define QS_SAVE_ERR_IO (-20)

struct QsVfs;

typedef struct QsSaveManager {
    char root[QS_SAVE_PATH_MAX];
    uint32_t max_backups;
    int initialized;
    uint32_t writes;
    uint32_t reads;
    uint32_t backup_restores;
    uint32_t corrupt_primary;
    uint32_t deletes;
    uint32_t exports;
    uint32_t imports;
    uint32_t restores;
    uint32_t resets;
    char last_error[128];
} QsSaveManager;

/* `root` is the per-profile save directory (created when absent). max_backups
 * is clamped to QS_SAVE_MAX_BACKUPS (0 disables backups). */
int qs_save_init(QsSaveManager *sm, const char *root, uint32_t max_backups);
void qs_save_destroy(QsSaveManager *sm);

/* Write slot payload atomically; the previous primary (if valid) rotates into
 * backup 1 and older backups shift up to max_backups. */
int qs_save_write(QsSaveManager *sm, uint32_t slot, const uint8_t *data,
                  uint32_t len);
/* Read a slot payload into a malloc'd buffer (caller frees). A corrupt primary
 * or a missing primary with a valid backup is recovered from the newest valid
 * backup. */
int qs_save_read(QsSaveManager *sm, uint32_t slot, uint8_t **data_out,
                 uint32_t *len_out);
int qs_save_slot_exists(QsSaveManager *sm, uint32_t slot, int *exists_out);
int qs_save_list(QsSaveManager *sm, uint32_t *slots, uint32_t cap,
                 uint32_t *count_out);
/* Delete a slot's primary and all of its backups. */
int qs_save_delete(QsSaveManager *sm, uint32_t slot);
/* Copy a valid backup (1..max_backups) back to the primary slot. */
int qs_save_restore_backup(QsSaveManager *sm, uint32_t slot,
                           uint32_t backup_index);
/* Same payload contract as read/write for profile import/export. */
int qs_save_export(QsSaveManager *sm, uint32_t slot, uint8_t **data_out,
                   uint32_t *len_out);
int qs_save_import(QsSaveManager *sm, uint32_t slot, const uint8_t *data,
                   uint32_t len);
int qs_save_reset(QsSaveManager *sm);
/* Build the primary/backup file path for diagnostics and tests; returns
 * QS_OK or QS_ERR_RANGE when the path does not fit. */
int qs_save_slot_path(const QsSaveManager *sm, uint32_t slot,
                      uint32_t backup_index, char *out, uint32_t out_cap);
/* Save/restore a slot payload through the guest VFS at guest_path (for
 * example an export under /var/mobile/Documents). The guest path is resolved
 * by qs_vfs (memory layer first, traversal rejected). */
int qs_save_export_to_vfs(QsSaveManager *sm, uint32_t slot,
                          struct QsVfs *vfs, const char *guest_path);
int qs_save_import_from_vfs(QsSaveManager *sm, uint32_t slot,
                            struct QsVfs *vfs, const char *guest_path);

#endif
