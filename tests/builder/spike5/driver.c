/* Synthetic Spike 5 driver: seed guest state, call lifted shard, print result. */
#include "qs_runtime.h"
#include <stdio.h>
#include <string.h>

void qs_fn(QsCpu *cpu);

int main(void) {
    QsCpu cpu;
    memset(&cpu, 0, sizeof cpu);
    memset(qs_mem, 0, sizeof qs_mem);
    cpu.r[2] = 0x100u;
    qs_mem_poke(0x104u, 0xDEADBEEFu);
    qs_fn(&cpu);
    printf("r1=%u r3=%08x flags=%u%u%u%u w108=%08x cksum=%08x\n",
           cpu.r[1], cpu.r[3], cpu.n, cpu.z, cpu.c, cpu.v,
           qs_mem_peek(0x108u), qs_mem_cksum());
    return 0;
}
