/* Quarkstar guest virtual file system (C runtime).
 * Original code; no game data. Lifter/runtime counterpart of the reference
 * runtime's guest path layer: read-only bundle root, writable per-profile data
 * root, synthetic in-memory files, guest path normalization with traversal
 * rejection, and case-insensitive host resolution on case-sensitive hosts.
 */
#ifndef QS_VFS_H
#define QS_VFS_H

#include <stddef.h>
#include <stdint.h>

#include "qs_loader.h"

#define QS_VFS_PATH_MAX 512u

#define QS_VFS_BUNDLE_PREFIX "/var/mobile/Applications/Quarkstar/gangstar4.app"
#define QS_VFS_HOME_PREFIX "/var/mobile"

typedef struct QsVfsFile {
    char *path;       /* normalized absolute guest path */
    uint8_t *data;
    uint32_t size;
    uint32_t cap;
    int is_dir;
} QsVfsFile;

typedef struct QsVfs {
    char bundle_root[QS_VFS_PATH_MAX]; /* read-only app bundle */
    char data_root[QS_VFS_PATH_MAX];   /* writable profile data root */
    char cwd[QS_VFS_PATH_MAX];
    QsVfsFile *files;
    uint32_t file_count;
    uint32_t file_cap;
    uint32_t memory_hits;
    uint32_t host_hits;
    uint32_t ci_hits;
    uint32_t rejections;
    uint32_t ambiguities;
} QsVfs;

/* Directory callback: name is the entry basename (not NUL-terminated beyond
 * name_len), is_dir is non-zero for directories. Return non-zero to stop. */
typedef int (*QsVfsDirFn)(void *user, const char *name, uint32_t name_len,
                          int is_dir);

int qs_vfs_init(QsVfs *v, const char *bundle_root, const char *data_root);
void qs_vfs_destroy(QsVfs *v);

/* Normalize an absolute or relative path from `cwd` (must be absolute and
 * normalized, or "/" when NULL). Collapses '.' and '..', rejects '..' above
 * root, backslashes, and paths that do not fit. Returns QS_OK and a normalized
 * absolute path (no trailing slash except "/"). */
int qs_vfs_normalize_path(const char *cwd, const char *path, char *out,
                          size_t out_size);
int qs_vfs_resolve_guest(QsVfs *v, const char *path, char *out,
                         size_t out_size);
int qs_vfs_set_cwd(QsVfs *v, const char *path);

/* Map a normalized guest path to a host root, if it names a bundle or data
 * location. writable is 1 for data paths and 0 for bundle paths. */
int qs_vfs_map_guest(const QsVfs *v, const char *guest_path, char *host_out,
                     size_t host_size, int *writable);
/* Resolve a guest path in host storage, applying case-insensitive component
 * matching where the exact case is absent. Detects ambiguous case collisions.
 * Returns QS_ERR_NOT_FOUND when no host file or directory exists. */
int qs_vfs_resolve_host(QsVfs *v, const char *guest_path, char *host_out,
                        size_t host_size, int *writable, int *is_dir);

/* Synthetic in-memory layer (used before host storage). */
int qs_vfs_mem_write(QsVfs *v, const char *guest_path, const uint8_t *data,
                     uint32_t size);
int qs_vfs_mem_mkdir(QsVfs *v, const char *guest_path);
int qs_vfs_mem_read(QsVfs *v, const char *guest_path, uint8_t *out,
                    uint32_t size, uint32_t *size_out);
int qs_vfs_mem_stat(const QsVfs *v, const char *guest_path, uint32_t *size,
                    int *is_dir);
int qs_vfs_mem_remove(QsVfs *v, const char *guest_path);

/* Flush non-directory memory files that map to writable data-root paths into
 * the host data root, creating parent directories as needed. Bundle-path
 * memory files are skipped (never written under bundle_root). */
int qs_vfs_export_memory(QsVfs *v, uint32_t *exported_out,
                         uint32_t *skipped_out);

/* Unified read/stat/list operations (memory first, then host). qs_vfs_read
 * allocates *data_out with malloc; the caller frees it. */
int qs_vfs_read(QsVfs *v, const char *guest_path, uint8_t **data_out,
                uint32_t *size_out);
int qs_vfs_stat(QsVfs *v, const char *guest_path, uint32_t *size,
                int *is_dir);
int qs_vfs_listdir(QsVfs *v, const char *guest_path, QsVfsDirFn fn,
                   void *user);

#endif
