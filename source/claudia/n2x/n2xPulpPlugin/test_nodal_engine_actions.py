#!/usr/bin/env python3
"""Settings panic and reboot actions change the AU's audio as the original's do.

Needs a test-hook build (PULP_NODAL_TEST_ENGINE_ACTIONS presses the actions at
given block indices) and the operator ROM; skips (77) otherwise. A held C4
from block 40 in a fast-pull render, then:
  * no action: the note still sounds at blocks 160-199 (the control);
  * "Note Off for every note" at block 100: blocks 160-199 are silent and a
    new note at block 300 sounds again;
  * "Reboot Device" at block 100 (the render pauses 6 s at block 102 so the
    new emulator can boot): the held note is gone from block 110 on, and a
    new note at block 300 sounds at the level of the first one.
"All Notes Off" sends CC 123 on 16 channels (native_nodal_panic covers the
events); the Nord Lead 2X firmware ignores CC 123, in the original as here, so
it has no audible effect to assert.
"""
from __future__ import annotations

import os
import re
import subprocess
import sys

SILENT = 1e-4
SOUNDING = 0.05


def render(probe: str, executable: str, actions: str | None, extra: list[str]) -> dict[str, float]:
    env = dict(os.environ)
    env.pop("PULP_NODAL_TEST_ENGINE_ACTIONS", None)
    if actions:
        env["PULP_NODAL_TEST_ENGINE_ACTIONS"] = actions
    env.setdefault("PULP_NODAL_CONFIG_PATH", os.devnull + ".absent")
    args = [probe, "--executable", executable, "--fast-pull-blocks", "400", "--boot-s", "4",
            "--note-on-at", "300", *extra]
    for window in ("60:99", "110:150", "160:199", "340:379"):
        args += ["--rms-window", window]
    out = subprocess.run(args, capture_output=True, text=True, env=env, timeout=300).stdout
    windows = {m.group(1): float(m.group(2)) for m in re.finditer(r"WINDOW (\d+:\d+) rms=([\d.]+)", out)}
    if len(windows) != 4:
        raise SystemExit(f"render failed ({actions}):\n{out}")
    if match := re.search(r"NODAL_TEST_REBOOT supported_before=(\d) supported_during=(\d)", out):
        windows["reboot_supported"] = (int(match.group(1)), int(match.group(2)))
    return windows


def main() -> int:
    if not os.environ.get("PULP_NODAL_ROM"):
        print("SKIP PULP_NODAL_ROM is not set")
        return 77
    probe, executable = sys.argv[1], sys.argv[2]
    control = render(probe, executable, None, [])
    every = render(probe, executable, "panic-every@100", [])
    reboot = render(probe, executable, "reboot@100", ["--pause-at", "102:6000"])
    supported = reboot.pop("reboot_supported", None)
    for name, w in (("none", control), ("note-off-every-note", every), ("reboot", reboot)):
        print(name, " ".join(f"{k}={v:.6f}" for k, v in w.items()))
    print(f"reboot supported before/during: {supported}")
    if supported != (1, 0):
        print("FAIL Reboot Device must be available before a reboot and unavailable while it runs")
        return 1
    if control["160:199"] < SOUNDING:
        print("FAIL control: the held note stopped without an action")
        return 1
    if every["160:199"] > SILENT or every["340:379"] < SOUNDING:
        print("FAIL Note Off for every note did not silence the held note (or killed the next one)")
        return 1
    if reboot["110:150"] > SILENT or reboot["160:199"] > SILENT:
        print("FAIL Reboot Device did not replace the running emulator")
        return 1
    if abs(reboot["340:379"] - reboot["60:99"]) > 0.02 * reboot["60:99"]:
        print("FAIL the rebooted emulator does not play at the level it had")
        return 1
    print("NODAL_ENGINE_ACTIONS_PASS control note-off-every-note reboot reboot-busy")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
