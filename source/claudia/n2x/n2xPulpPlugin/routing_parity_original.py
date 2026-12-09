#!/usr/bin/env python3
"""Side-by-side of the MIDI routing matrix: the original plug-in vs the Pulp build.

Operator tool, not a ctest. For each matrix preset it plays C4 from the host,
measures the RMS while the note holds, sends CC7 = 20 from the host (the n2x
controller map routes CC7 to Gain), and measures the RMS again.

* Original: launched through the fork's OriginalSession (its own MCP server, a
  scratch TUS_DATA_FOLDER, so the operator's config is never touched). The
  matrix is set by patching the MiRM chunk of get_plugin_state and applying it
  with set_plugin_state; MIDI goes in with send_midi source=host and the RMS
  comes from record_start / record_stop.
* Port: the hooks-build AU probe, fast-pull render, with the same matrix given
  as an .mmcfg preset through PULP_NODAL_TEST_ROUTING_MMCFG.

Usage:
  routing_parity_original.py --orig-host <orig_pm_host> --session-dir <fork patchdb-parity dir>
      --probe <hooks native_nodal_au_idle_wakeups> --executable <hooks AU binary> --out <dir>
"""
from __future__ import annotations

import argparse
import base64
import json
import os
import re
import subprocess
import sys
import time
from pathlib import Path

SOURCES = ["Unknown", "Device", "Editor", "Host", "Physical", "Internal"]
NOTE, CONTROLLER, ALL = 0x01, 0x04, 0xFF
TYPE_NAMES = ["Note", "SysEx", "Controller", "PolyPressure", "Aftertouch", "PitchBend", "ProgramChange", "Other"]
HOST, DEVICE = SOURCES.index("Host"), SOURCES.index("Device")

# Host -> Device cell per scenario; every other cell keeps the plug-in default.
SCENARIOS = {
    "default": ALL,
    "host-note-blocked": ALL & ~NOTE,
    "host-controller-blocked": ALL & ~CONTROLLER,
    "host-controller-only": CONTROLLER,
}


def patch_mirm(state: bytes, host_to_device: int) -> bytes:
    at = state.find(b"MiRM")
    if at < 0:
        raise SystemExit("original state has no MiRM chunk")
    size = int.from_bytes(state[at + 8:at + 12], "little")
    if size != 36:
        raise SystemExit(f"unexpected MiRM size {size}")
    cells = bytearray(state[at + 12:at + 48])
    cells[HOST * 6 + DEVICE] = host_to_device
    return state[:at + 12] + bytes(cells) + state[at + 48:]


def default_cells(state: bytes) -> list[int]:
    at = state.find(b"MiRM")
    return list(state[at + 12:at + 48])


def mmcfg(cells: list[int]) -> str:
    lines = ["version = 1"]
    for s in range(1, 5):
        for d in range(1, 5):
            if s != d:
                for bit, name in enumerate(TYPE_NAMES):
                    lines.append(f"route_{SOURCES[s]}_{SOURCES[d]}_{name} = {(cells[s * 6 + d] >> bit) & 1}")
    return "\n".join(lines) + "\n"


def original(args, name: str, host_to_device: int) -> dict:
    sys.path.insert(0, args.session_dir)
    from orig_session import OriginalSession  # noqa: E402  (fork tool, read-only)

    with OriginalSession(args.orig_host, str(Path(args.out) / f"orig-{name}"), seconds=240) as s:
        base = base64.b64decode(s.call("get_plugin_state")["data"])
        s.call("set_plugin_state", data=base64.b64encode(patch_mirm(base, host_to_device)).decode())
        time.sleep(1.0)
        applied = default_cells(base64.b64decode(s.call("get_plugin_state")["data"]))

        def window(seconds: float) -> float:
            s.call("record_start", duration_ms=int(seconds * 1000) + 500)
            time.sleep(seconds)
            return float(s.call("record_stop")["rms"])

        s.call("send_midi", status=0x90, data1=60, data2=100, source="host")
        time.sleep(0.5)
        note = window(1.2)
        s.call("send_midi", status=0xB0, data1=7, data2=20, source="host")
        time.sleep(0.4)
        after = window(1.2)
        s.call("send_midi", status=0x80, data1=60, data2=0, source="host")
        return {"note_rms": note, "after_cc7_rms": after, "host_to_device_cell": applied[HOST * 6 + DEVICE],
                "default_cells": default_cells(base)}


def port(args, name: str, cells: list[int]) -> dict:
    preset = Path(args.out) / f"{name}.mmcfg"
    preset.write_text(mmcfg(cells), encoding="utf-8")
    env = dict(os.environ)
    env["PULP_NODAL_TEST_ROUTING_MMCFG"] = str(preset)
    env.setdefault("PULP_NODAL_CONFIG_PATH", os.devnull + ".absent")
    out = subprocess.run([args.probe, "--executable", args.executable, "--fast-pull-blocks", "300",
                          "--boot-s", "4", "--cc-at", "150:7:20",
                          "--rms-window", "80:149", "--rms-window", "200:299"],
                         capture_output=True, text=True, env=env, timeout=300).stdout
    rms = [float(v) for v in re.findall(r"WINDOW \d+:\d+ rms=([0-9.]+)", out)]
    if len(rms) != 2:
        raise SystemExit(f"port probe gave no RMS windows ({name}):\n{out[-2000:]}")
    return {"note_rms": rms[0], "after_cc7_rms": rms[1]}


def verdict(r: dict) -> str:
    sounding = r["note_rms"] > 0.01
    cc_applied = sounding and r["after_cc7_rms"] < 0.25 * r["note_rms"]
    return ("sounds" if sounding else "silent") + (", cc7-applied" if cc_applied else ", cc7-ignored" if sounding else "")


def main() -> int:
    p = argparse.ArgumentParser()
    for flag in ("--orig-host", "--session-dir", "--probe", "--executable", "--out"):
        p.add_argument(flag, required=True)
    args = p.parse_args()
    Path(args.out).mkdir(parents=True, exist_ok=True)
    results, same = {}, True
    for name, cell in SCENARIOS.items():
        o = original(args, name, cell)
        cells = list(o["default_cells"])
        cells[HOST * 6 + DEVICE] = cell
        q = port(args, name, cells)
        results[name] = {"original": o, "port": q, "original_verdict": verdict(o), "port_verdict": verdict(q)}
        match = verdict(o) == verdict(q)
        same &= match
        print(f"{name:26s} original: {verdict(o):22s} note={o['note_rms']:.4f} after={o['after_cc7_rms']:.4f} | "
              f"port: {verdict(q):22s} note={q['note_rms']:.4f} after={q['after_cc7_rms']:.4f} "
              f"{'MATCH' if match else 'DIFFER'}")
    (Path(args.out) / "routing-parity.json").write_text(json.dumps(results, indent=2), encoding="utf-8")
    print("ROUTING_PARITY", "MATCH" if same else "DIFFER")
    return 0 if same else 1


if __name__ == "__main__":
    raise SystemExit(main())
