#!/usr/bin/env python3
"""The CLAP plug-in's MIDI output to the host follows the routing matrix.

Test-hook build (PULP_NODAL_TEST_ROUTING_MMCFG starts an instance from an
.mmcfg preset) with the operator ROM; skips (77) otherwise. The CLAP probe
automates three parameters and plays a note, and counts the CLAP output
events the plug-in sends to the host:
  * default matrix (Editor->Host and Device->Host on, as in the original):
    the editor's SysEx for the automated parameters reaches the host;
  * a preset with every Editor->Host and Device->Host cell off: no MIDI and
    no SysEx reach the host (parameter echoes are not MIDI and stay).
"""
from __future__ import annotations

import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

SOURCES = ["Device", "Editor", "Host", "Physical"]
TYPES = ["Note", "SysEx", "Controller", "PolyPressure", "Aftertouch", "PitchBend", "ProgramChange", "Other"]
DEFAULTS = {("Device", "Editor"), ("Editor", "Device"), ("Physical", "Device"), ("Device", "Physical"),
            ("Host", "Device"), ("Host", "Editor"), ("Editor", "Host"), ("Physical", "Editor")}


def preset(root: Path, name: str, off: set[tuple[str, str]]) -> Path:
    lines = ["version = 1"]
    for s in SOURCES:
        for d in SOURCES:
            if s != d:
                for t in TYPES:
                    lines.append(f"route_{s}_{d}_{t} = {1 if (s, d) in DEFAULTS and (s, d) not in off else 0}")
    path = root / f"{name}.mmcfg"
    path.write_text("\n".join(lines) + "\n", encoding="utf-8")
    return path


def run(probe: str, executable: str, mmcfg: Path | None) -> dict[str, int]:
    env = dict(os.environ)
    env.pop("PULP_NODAL_TEST_ROUTING_MMCFG", None)
    if mmcfg:
        env["PULP_NODAL_TEST_ROUTING_MMCFG"] = str(mmcfg)
    env.setdefault("PULP_NODAL_CONFIG_PATH", os.devnull + ".absent")
    out = subprocess.run([probe, executable, "512", "44100", "1000", "0", "200",
                          "com.pulp.importer.native-nodal-rml-proof"],
                         capture_output=True, text=True, env=env, timeout=300).stdout
    match = re.search(r"CLAP_HOST_OUT midi=(\d+) sysex=(\d+) note=(\d+) other=(\d+)", out)
    if not match or "native Nodal CLAP probe: PASS" not in out:
        raise SystemExit(f"CLAP probe failed ({mmcfg}):\n{out[-3000:]}")
    return dict(zip(("midi", "sysex", "note", "other"), map(int, match.groups())))


def main() -> int:
    if not os.environ.get("PULP_NODAL_ROM"):
        print("SKIP PULP_NODAL_ROM is not set")
        return 77
    probe, executable = sys.argv[1], sys.argv[2]
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        default = run(probe, executable, None)
        blocked = run(probe, executable, preset(root, "no-host-out", {("Editor", "Host"), ("Device", "Host")}))
        print(f"host_out default={default} blocked={blocked}")
        if default["sysex"] + default["midi"] == 0:
            print("FAIL the default matrix sent no MIDI to the host")
            return 1
        if blocked["sysex"] + blocked["midi"] != 0:
            print("FAIL MIDI reached the host with Editor->Host and Device->Host off")
            return 1
    print("NODAL_CLAP_HOST_OUT_PASS default-delivers blocked-silent")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
