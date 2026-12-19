/* Quarkstar VA map / crash symbolizer (Phase 3 scaffold).
 * Maps a guest PC back to a lifted symbol + shard using a builder-written map.
 */
#ifndef QS_CRASH_H
#define QS_CRASH_H

#include <stdint.h>

#define QS_SYM_NAME_MAX 48
#define QS_MAX_SYMBOLS 4096

typedef struct QsSymbol {
    uint32_t va;
    char symbol[QS_SYM_NAME_MAX];
    char shard[QS_SYM_NAME_MAX];
} QsSymbol;

/* Load a VA map (lines: "<hex-va> <symbol> <shard>"). Returns count or -1. */
int qs_crash_load_map(const char *path, QsSymbol *syms, int cap);

/* Index of the greatest symbol VA <= pc, or -1 when pc is below all symbols. */
int qs_crash_lookup(const QsSymbol *syms, int count, uint32_t pc);

/* Format "0x<pc> -> <symbol>+0x<off> [<shard>]" into out. Returns 0 or -1. */
int qs_crash_format(const QsSymbol *syms, int count, uint32_t pc, char *out, int out_cap);

#endif
