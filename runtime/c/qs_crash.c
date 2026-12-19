/* Quarkstar VA map / crash symbolizer implementation (Phase 3 scaffold). */
#include "qs_crash.h"

#include <stdio.h>
#include <string.h>

int qs_crash_load_map(const char *path, QsSymbol *syms, int cap) {
    FILE *f = fopen(path, "r");
    char line[256];
    int count = 0;
    if (f == NULL) return -1;
    while (fgets(line, (int)sizeof line, f) != NULL) {
        unsigned int va = 0;
        char sym[QS_SYM_NAME_MAX];
        char shard[QS_SYM_NAME_MAX];
        if (line[0] == '#' || line[0] == '\n') continue;
        if (sscanf(line, "%x %47s %47s", &va, sym, shard) != 3) {
            fclose(f);
            return -1;
        }
        if (count >= cap) break;
        syms[count].va = (uint32_t)va;
        memcpy(syms[count].symbol, sym, QS_SYM_NAME_MAX);
        memcpy(syms[count].shard, shard, QS_SYM_NAME_MAX);
        count++;
    }
    fclose(f);
    return count;
}

int qs_crash_lookup(const QsSymbol *syms, int count, uint32_t pc) {
    int best = -1;
    for (int i = 0; i < count; i++) {
        if (syms[i].va <= pc && (best < 0 || syms[i].va > syms[best].va)) best = i;
    }
    return best;
}

int qs_crash_format(const QsSymbol *syms, int count, uint32_t pc, char *out, int out_cap) {
    int idx = qs_crash_lookup(syms, count, pc);
    if (idx < 0 || out_cap <= 0) return -1;
    snprintf(out, (size_t)out_cap, "0x%08x -> %s+0x%x [%s]", (unsigned)pc,
             syms[idx].symbol, (unsigned)(pc - syms[idx].va), syms[idx].shard);
    return 0;
}
