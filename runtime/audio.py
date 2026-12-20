"""Headless AudioToolbox/AudioSession/AudioUnit host shims.

The bring-up runtime only needs the guest audio start-up path to complete and
record its render callback; real device playback belongs to the host audio
phase.  All functions return Darwin's ``noErr`` (0) and validate/fill the
guest out-parameters the way CoreAudio does for the queried properties.
"""

from __future__ import annotations


class AudioRuntime:
    def __init__(self, exe):
        self.exe = exe
        self.component = 0
        self.units: dict[int, dict] = {}
        self.render_callback = None
        self.interruption_callback = None
        self.started = False

    def _handle(self) -> int:
        return self.exe.alloc(4, 4)

    def component_find_next(self, _exe, _cpu, _mem):
        if not self.component:
            self.component = self._handle()
        return self.component

    def component_instance_new(self, _exe, cpu, mem):
        comp, out_unit = cpu.r[0], cpu.r[1]
        unit = self._handle()
        self.units[unit] = {"component": comp, "props": {}}
        if out_unit:
            mem.write32(out_unit, unit)
        return 0

    def component_instance_dispose(self, _exe, cpu, _mem):
        self.units.pop(cpu.r[0], None)
        return 0

    def audio_session_initialize(self, _exe, cpu, _mem):
        self.interruption_callback = (cpu.r[2], cpu.r[3])
        return 0

    def audio_session_set_active(self, _exe, _cpu, _mem):
        return 0

    def audio_session_get_property(self, _exe, cpu, mem):
        size_ptr, data = cpu.r[1], cpu.r[2]
        if size_ptr:
            size = mem.read32(size_ptr)
            if data and size:
                mem.write_bytes(data, b"\x00" * min(size, 4096))
        return 0

    def audio_session_set_property(self, _exe, _cpu, _mem):
        return 0

    def audio_unit_set_property(self, _exe, cpu, mem):
        unit, prop_id, _scope, _elem, data, size = (
            cpu.r[0], cpu.r[1], cpu.r[2], cpu.r[3],
            mem.read32(cpu.r[13]), mem.read32(cpu.r[13] + 4),
        )
        info = self.units.setdefault(unit, {"props": {}})
        info["props"][prop_id] = (data, size)
        # kAudioUnitProperty_SetRenderCallback = 23.  The struct is
        # { AURenderCallback inputProc; void *inputProcRefCon; }.
        if prop_id == 23 and data and size >= 8:
            info["render_callback"] = (mem.read32(data), mem.read32(data + 4))
            self.render_callback = info["render_callback"]
        return 0

    def audio_unit_initialize(self, _exe, _cpu, _mem):
        return 0

    def audio_unit_uninitialize(self, _exe, _cpu, _mem):
        return 0

    def audio_output_unit_start(self, _exe, _cpu, _mem):
        self.started = True
        return 0

    def audio_output_unit_stop(self, _exe, _cpu, _mem):
        self.started = False
        return 0

    def shims(self) -> dict:
        return {
            "_AudioSessionInitialize": self.audio_session_initialize,
            "_AudioSessionSetActive": self.audio_session_set_active,
            "_AudioSessionGetProperty": self.audio_session_get_property,
            "_AudioSessionSetProperty": self.audio_session_set_property,
            "_AudioComponentFindNext": self.component_find_next,
            "_AudioComponentInstanceNew": self.component_instance_new,
            "_AudioComponentInstanceDispose": self.component_instance_dispose,
            "_AudioUnitSetProperty": self.audio_unit_set_property,
            "_AudioUnitInitialize": self.audio_unit_initialize,
            "_AudioUnitUninitialize": self.audio_unit_uninitialize,
            "_AudioOutputUnitStart": self.audio_output_unit_start,
            "_AudioOutputUnitStop": self.audio_output_unit_stop,
        }
