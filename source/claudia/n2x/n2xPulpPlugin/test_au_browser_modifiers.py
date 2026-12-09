#!/usr/bin/env python3
"""Cmd-click, Shift-click and right-click (--browser-modifiers), or a drag of a row
onto Favourites and back with Shift (--browser-drag), as AppKit delivers them into
the AU editor's patch browser (native_nodal_au_browser_probe), on a fixture bank in
a scratch database. --mode recall-order runs --recall-order: a knob edit and a
database recall with no audio between them, where the recall must win. Needs
PULP_NODAL_ROM; skips (77) without it."""

from __future__ import annotations

import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("probe")
    ap.add_argument("fixture_writer")
    ap.add_argument("au")
    ap.add_argument("--scratch", required=True)
    ap.add_argument("--mode", default="modifiers", choices=("modifiers", "drag", "file-drop", "parts", "store", "recall-order"))
    args = ap.parse_args()
    if not os.environ.get("PULP_NODAL_ROM"):
        print("SKIP PULP_NODAL_ROM unset")
        return 77
    scratch = Path(args.scratch)
    shutil.rmtree(scratch, ignore_errors=True)
    presets = scratch / "presets"
    subprocess.run([args.fixture_writer, "--write-fixture", str(presets)], check=True)
    env = dict(os.environ, PULP_NODAL_PRESET_DIR=str(presets), PULP_AU_FACTORY="NativeNodalRmlProofAUFactory",
               PULP_AU_SUBTYPE="Nnrl", TUS_DATA_FOLDER=str(scratch / "user") + "/",
               PULP_NODAL_PM_CONFIG_PATH=str(scratch / "pm-config"), PULP_GUI_PROBE_PM=str(scratch / "probe"))
    env.pop("DYLD_LIBRARY_PATH", None)
    flag = "--recall-order" if args.mode == "recall-order" else "--browser-" + args.mode
    run = subprocess.run([args.probe, args.au, flag], env=env, capture_output=True, text=True, timeout=240)
    for line in run.stdout.splitlines():
        if line.startswith("AU_"):
            print(line)
    if run.returncode != 0:
        sys.stderr.write(run.stderr[-3000:])
        return run.returncode
    # a probe that does not know the mode runs something else and exits 0: only its result line counts
    marker = ("AU_RECALL_ORDER PASS=1" if args.mode == "recall-order"
              else "AU_BROWSER_" + args.mode.replace("-", "_").upper() + " PASS=1")
    if not any(line.startswith(marker) for line in run.stdout.splitlines()):
        print(f"FAIL no '{marker}' line from the probe")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
