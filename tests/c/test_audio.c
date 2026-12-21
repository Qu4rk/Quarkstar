/* Synthetic tests for the C runtime AudioToolbox / AudioSession / AudioUnit
 * host shims (qs_audio). No game data: hand-built guest memory only. */
#include "qs_audio.h"

#include <stdio.h>
#include <string.h>

static int failures = 0;
static int checks = 0;

#define CHECK(cond)                                                          \
    do {                                                                     \
        checks++;                                                            \
        if (!(cond)) {                                                       \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
            failures++;                                                      \
        }                                                                    \
    } while (0)

#define TEST_SP 0x2F000u

static const char *audio_names[] = {
    "_AudioComponentFindNext",
    "_AudioComponentInstanceDispose",
    "_AudioComponentInstanceNew",
    "_AudioOutputUnitStart",
    "_AudioOutputUnitStop",
    "_AudioSessionGetProperty",
    "_AudioSessionInitialize",
    "_AudioSessionSetActive",
    "_AudioSessionSetProperty",
    "_AudioUnitInitialize",
    "_AudioUnitSetProperty",
    "_AudioUnitUninitialize",
};

static int call4(QsImportBridge *ib, QsGuestMemory *mem, QsCpu *cpu,
                 const char *name, uint32_t a, uint32_t b, uint32_t c,
                 uint32_t d) {
    qs_cpu_reset(cpu);
    cpu->r[0] = a;
    cpu->r[1] = b;
    cpu->r[2] = c;
    cpu->r[3] = d;
    cpu->r[13] = TEST_SP;
    return qs_import_call(ib, mem, cpu, name, 0u);
}

int main(void) {
    QsGuestMemory mem;
    QsHeap heap;
    QsAudio audio;
    QsImportBridge ib;
    QsCpu cpu;
    uint32_t i, v, component, unit, unit2, out_unit;
    const QsAudioUnit *rec;

    CHECK(qs_mem_init(&mem) == QS_OK);
    CHECK(qs_mem_map(&mem, 0x20000u, 0x10000u, NULL, 0u,
                     QS_PROT_READ | QS_PROT_WRITE, "audio") == QS_OK);
    CHECK(qs_heap_init(&heap, &mem, 0x60000000u, 0x100000u) == QS_OK);
    qs_audio_init(&audio, &mem, &heap);
    CHECK(qs_import_init(&ib) == QS_OK);
    CHECK(qs_audio_register_imports(&ib, &audio) == QS_OK);
    CHECK(ib.count == 12u);
    for (i = 0u; i < (uint32_t)(sizeof audio_names / sizeof audio_names[0]);
         i++) {
        if (qs_import_find(&ib, audio_names[i]) < 0) {
            fprintf(stderr, "missing import: %s\n", audio_names[i]);
            failures++;
        }
        checks++;
    }

    /* ---- component discovery / instances ----------------------------- */
    CHECK(call4(&ib, &mem, &cpu, "_AudioComponentFindNext", 0u, 0u, 0u,
                0u) == QS_OK);
    component = cpu.r[0];
    CHECK(component != 0u);
    CHECK(call4(&ib, &mem, &cpu, "_AudioComponentFindNext", 0u, 0u, 0u,
                0u) == QS_OK);
    CHECK(cpu.r[0] == component);
    CHECK(audio.component_finds == 2u);

    CHECK(qs_mem_write32(&mem, 0x20100u, 0u) == QS_OK);
    CHECK(call4(&ib, &mem, &cpu, "_AudioComponentInstanceNew", component,
                0x20100u, 0u, 0u) == QS_OK);
    CHECK(cpu.r[0] == 0u);
    CHECK(qs_mem_read32(&mem, 0x20100u, &unit) == QS_OK);
    CHECK(unit != 0u && unit != component);
    rec = qs_audio_find_unit(&audio, unit);
    CHECK(rec != NULL);
    CHECK(rec != NULL && rec->component == component);
    CHECK(audio.units_created == 1u);

    CHECK(qs_mem_write32(&mem, 0x20104u, 0u) == QS_OK);
    CHECK(call4(&ib, &mem, &cpu, "_AudioComponentInstanceNew", component,
                0x20104u, 0u, 0u) == QS_OK);
    CHECK(qs_mem_read32(&mem, 0x20104u, &unit2) == QS_OK);
    CHECK(unit2 != 0u && unit2 != unit);
    CHECK(audio.units_created == 2u);
    CHECK(qs_audio_find_unit(&audio, unit2) != NULL);

    /* ---- audio session ----------------------------------------------- */
    CHECK(call4(&ib, &mem, &cpu, "_AudioSessionInitialize", 0x1000u,
                0x2000u, 0x1234u, 0x5678u) == QS_OK);
    CHECK(cpu.r[0] == 0u);
    CHECK(audio.session_initialized == 1);
    CHECK(audio.interruption_callback == 0x1234u);
    CHECK(audio.interruption_user == 0x5678u);
    CHECK(call4(&ib, &mem, &cpu, "_AudioSessionSetActive", 1u, 0u, 0u, 0u) ==
          QS_OK);
    CHECK(audio.session_active == 1);
    CHECK(call4(&ib, &mem, &cpu, "_AudioSessionSetActive", 0u, 0u, 0u, 0u) ==
          QS_OK);
    CHECK(audio.session_active == 0);
    CHECK(call4(&ib, &mem, &cpu, "_AudioSessionSetProperty", 0x61756877u, 4u,
                0x20200u, 0u) == QS_OK);
    CHECK(audio.session_set_calls == 1u);
    for (i = 0u; i < 32u; i++) {
        CHECK(qs_mem_write8(&mem, 0x20300u + i, 0xFFu) == QS_OK);
    }
    CHECK(qs_mem_write32(&mem, 0x20200u, 32u) == QS_OK);
    CHECK(qs_mem_write8(&mem, 0x20320u, 0xFFu) == QS_OK);
    CHECK(call4(&ib, &mem, &cpu, "_AudioSessionGetProperty", 0x61756877u,
                0x20200u, 0x20300u, 0u) == QS_OK);
    CHECK(cpu.r[0] == 0u);
    for (i = 0u; i < 32u; i++) {
        v = 0xFFu;
        CHECK(qs_mem_read8(&mem, 0x20300u + i, &v) == QS_OK);
        CHECK(v == 0u);
    }
    v = 0xFFu;
    CHECK(qs_mem_read8(&mem, 0x20320u, &v) == QS_OK && v == 0xFFu);
    CHECK(audio.session_get_calls == 1u);
    /* Oversized property requests are capped at 4096 bytes. */
    CHECK(qs_mem_write32(&mem, 0x20204u, 0x10000u) == QS_OK);
    CHECK(qs_mem_write8(&mem, 0x22000u, 0xEEu) == QS_OK);
    CHECK(qs_mem_write8(&mem, 0x22FFFu, 0xEEu) == QS_OK);
    CHECK(call4(&ib, &mem, &cpu, "_AudioSessionGetProperty", 0x61756877u,
                0x20204u, 0x21000u, 0u) == QS_OK);
    v = 0xEEu;
    CHECK(qs_mem_read8(&mem, 0x21000u, &v) == QS_OK && v == 0u);
    v = 0xEEu;
    CHECK(qs_mem_read8(&mem, 0x21FFFu, &v) == QS_OK && v == 0u);
    v = 0xEEu;
    CHECK(qs_mem_read8(&mem, 0x22000u, &v) == QS_OK && v == 0xEEu);
    CHECK(audio.session_get_calls == 2u);

    /* ---- audio unit properties (data/size on the stack) -------------- */
    CHECK(qs_mem_write32(&mem, 0x20400u, 0x9001u) == QS_OK);
    CHECK(qs_mem_write32(&mem, 0x20404u, 0x9002u) == QS_OK);
    CHECK(qs_mem_write32(&mem, TEST_SP, 0x20400u) == QS_OK);
    CHECK(qs_mem_write32(&mem, TEST_SP + 4u, 8u) == QS_OK);
    CHECK(call4(&ib, &mem, &cpu, "_AudioUnitSetProperty", unit, 23u, 0u, 0u) ==
          QS_OK);
    CHECK(cpu.r[0] == 0u);
    CHECK(audio.render_callback == 0x9001u);
    CHECK(audio.render_user == 0x9002u);
    CHECK(audio.render_property_sets == 1u);
    rec = qs_audio_find_unit(&audio, unit);
    CHECK(rec != NULL);
    CHECK(rec != NULL && rec->render_callback == 0x9001u);
    CHECK(rec != NULL && rec->render_user == 0x9002u);
    CHECK(rec != NULL && rec->set_property_calls == 1u);
    CHECK(rec != NULL && rec->last_property == 23u);
    CHECK(rec != NULL && rec->last_data == 0x20400u);
    CHECK(rec != NULL && rec->last_size == 8u);
    CHECK(qs_mem_write32(&mem, TEST_SP, 0x20408u) == QS_OK);
    CHECK(qs_mem_write32(&mem, TEST_SP + 4u, 4u) == QS_OK);
    CHECK(call4(&ib, &mem, &cpu, "_AudioUnitSetProperty", unit, 8u, 1u, 2u) ==
          QS_OK);
    rec = qs_audio_find_unit(&audio, unit);
    CHECK(rec != NULL && rec->set_property_calls == 2u);
    CHECK(rec != NULL && rec->last_property == 8u);
    CHECK(rec != NULL && rec->last_scope == 1u);
    CHECK(rec != NULL && rec->last_element == 2u);
    CHECK(rec != NULL && rec->last_data == 0x20408u);
    CHECK(rec != NULL && rec->last_size == 4u);
    CHECK(audio.render_property_sets == 1u);
    /* Unknown unit handle still reads the stack cleanly and returns 0. */
    CHECK(call4(&ib, &mem, &cpu, "_AudioUnitSetProperty", 0xDEADBEEFu, 9u,
                0u, 0u) == QS_OK);
    CHECK(cpu.r[0] == 0u);

    /* ---- lifecycle --------------------------------------------------- */
    CHECK(call4(&ib, &mem, &cpu, "_AudioUnitInitialize", unit, 0u, 0u, 0u) ==
          QS_OK);
    rec = qs_audio_find_unit(&audio, unit);
    CHECK(rec != NULL && rec->initialized == 1);
    CHECK(rec != NULL && rec->started == 0);
    CHECK(call4(&ib, &mem, &cpu, "_AudioOutputUnitStart", unit, 0u, 0u,
                0u) == QS_OK);
    rec = qs_audio_find_unit(&audio, unit);
    CHECK(audio.started == 1);
    CHECK(audio.output_starts == 1u);
    CHECK(rec != NULL && rec->started == 1);
    CHECK(call4(&ib, &mem, &cpu, "_AudioOutputUnitStop", unit, 0u, 0u, 0u) ==
          QS_OK);
    rec = qs_audio_find_unit(&audio, unit);
    CHECK(audio.started == 0);
    CHECK(audio.output_stops == 1u);
    CHECK(rec != NULL && rec->started == 0);
    CHECK(call4(&ib, &mem, &cpu, "_AudioUnitUninitialize", unit, 0u, 0u,
                0u) == QS_OK);
    rec = qs_audio_find_unit(&audio, unit);
    CHECK(rec != NULL && rec->initialized == 0);

    /* ---- dispose ----------------------------------------------------- */
    CHECK(call4(&ib, &mem, &cpu, "_AudioComponentInstanceDispose", unit2, 0u,
                0u, 0u) == QS_OK);
    CHECK(qs_audio_find_unit(&audio, unit2) == NULL);
    CHECK(audio.units_disposed == 1u);
    CHECK(call4(&ib, &mem, &cpu, "_AudioComponentInstanceDispose", 0x12345678u,
                0u, 0u, 0u) == QS_OK);
    CHECK(audio.units_disposed == 1u);
    CHECK(qs_audio_find_unit(&audio, unit) != NULL);
    CHECK(audio.import_calls > 15u);
    (void)out_unit;

    qs_audio_destroy(&audio);
    qs_import_destroy(&ib);
    qs_heap_destroy(&heap);
    qs_mem_destroy(&mem);
    printf("qs_audio_tests: %d checks, %d failure(s)\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
