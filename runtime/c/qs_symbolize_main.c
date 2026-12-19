/* qs-symbolize: map a guest PC back to a lifted symbol and shard.
 * Usage: qs-symbolize MAP.tsv PC(hex)
 */
#include "qs_crash.h"

#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv) {
    QsSymbol syms[QS_MAX_SYMBOLS];
    char out[160];
    int count;
    unsigned long pc;
    char *end = NULL;

    if (argc != 3) {
        fprintf(stderr, "usage: %s MAP.tsv PC\n", argv[0]);
        return 2;
    }
    count = qs_crash_load_map(argv[1], syms, QS_MAX_SYMBOLS);
    if (count < 0) {
        fprintf(stderr, "qs-symbolize: cannot read map '%s'\n", argv[1]);
        return 2;
    }
    pc = strtoul(argv[2], &end, 16);
    if (end == argv[2] || pc > 0xffffffffUL) {
        fprintf(stderr, "qs-symbolize: invalid PC '%s'\n", argv[2]);
        return 2;
    }
    if (qs_crash_format(syms, count, (uint32_t)pc, out, (int)sizeof out) != 0) {
        printf("unmapped 0x%08lx\n", pc);
        return 1;
    }
    printf("%s\n", out);
    return 0;
}
