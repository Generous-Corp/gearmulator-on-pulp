#!/usr/bin/env python3
"""Host MIDI reaches the emulator only through the routing matrix.

Test-hook build (PULP_NODAL_TEST_ROUTING_MMCFG starts an instance from an
.mmcfg preset) with the operator ROM; skips (77) otherwise. A held C4 from the
host in a fast-pull render:
  * default matrix (the original's): the note sounds (control);
  * a preset with route_Host_Device_Note = 0: silence;
  * a preset with only route_Host_Device_Controller = 0: the note still
    sounds (the cell, not the whole route, is what is switched off);
  * a state saved from the Note-off instance and loaded into a default
    instance (no preset): silence, so the matrix travels in the state (MiRM).
"""
from __future__ import annotations

import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

SILENT = 1e-4
SOUNDING = 0.05
DEFAULT_ROUTES = None


def render(probe: str, executable: str, preset: Path | None, extra: list[str] = ()) -> float:
    env = dict(os.environ)
    env.pop("PULP_NODAL_TEST_ROUTING_MMCFG", None)
    if preset:
        env["PULP_NODAL_TEST_ROUTING_MMCFG"] = str(preset)
    env.setdefault("PULP_NODAL_CONFIG_PATH", os.devnull + ".absent")
    out = subprocess.run([probe, "--executable", executable, "--fast-pull-blocks", "200", "--boot-s", "4",
                          "--rms-window", "80:199", *extra],
                         capture_output=True, text=True, env=env, timeout=300).stdout
    match = re.search(r"WINDOW 80:199 rms=([\d.]+)", out)
    if not match:
        raise SystemExit(f"render failed ({preset}):\n{out}")
    return float(match.group(1))


def preset_with(root: Path, name: str, changes: dict[str, str]) -> Path:
    # Every route key of the original's default matrix, then the changes.
    lines = []
    sources = ["Device", "Editor", "Host", "Physical"]
    types = ["Note", "SysEx", "Controller", "PolyPressure", "Aftertouch", "PitchBend", "ProgramChange", "Other"]
    defaults = {("Device", "Editor"), ("Editor", "Device"), ("Physical", "Device"), ("Device", "Physical"),
                ("Host", "Device"), ("Host", "Editor"), ("Editor", "Host"), ("Physical", "Editor")}
    lines.append("version = 1")
    for s in sources:
        for d in sources:
            if s == d:
                continue
            for t in types:
                key = f"route_{s}_{d}_{t}"
                lines.append(f"{key} = {changes.get(key, '1' if (s, d) in defaults else '0')}")
    path = root / f"{name}.mmcfg"
    path.write_text("\n".join(lines) + "\n", encoding="utf-8")
    return path


def main() -> int:
    if not os.environ.get("PULP_NODAL_ROM"):
        print("SKIP PULP_NODAL_ROM is not set")
        return 77
    probe, executable = sys.argv[1], sys.argv[2]
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        control = render(probe, executable, None)
        note_off = preset_with(root, "no-host-notes", {"route_Host_Device_Note": "0"})
        cc_off = preset_with(root, "no-host-cc", {"route_Host_Device_Controller": "0"})
        blocked = render(probe, executable, note_off, ["--save-state", str(root / "blocked.state")])
        cc_only = render(probe, executable, cc_off)
        restored = render(probe, executable, None, ["--load-state", str(root / "blocked.state")])
        print(f"rms default={control:.6f} host_note_off={blocked:.6f} host_cc_off={cc_only:.6f} "
              f"state_restored={restored:.6f}")
        if control < SOUNDING:
            print("FAIL control: the default matrix did not pass host notes")
            return 1
        if blocked > SILENT:
            print("FAIL route_Host_Device_Note = 0 still let host notes through")
            return 1
        if cc_only < SOUNDING:
            print("FAIL switching off host controllers also blocked notes")
            return 1
        if restored > SILENT:
            print("FAIL the routing matrix did not travel in the state")
            return 1
    print("NODAL_ROUTING_AUDIO_PASS default note-cell cc-cell state")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
