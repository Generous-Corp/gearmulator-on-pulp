#!/usr/bin/env python3
"""Locks and links as AppKit delivers them: right-clicks on a knob and clicks on the
document's menus (native_nodal_au_browser_probe --regions). A linked part moves by the
same step; a locked region keeps its values across a patch load, and the same load
without the lock changes them; so does a MIDI program change into the part. Needs PULP_NODAL_ROM; skips (77) without it."""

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
    args = ap.parse_args()
    if not os.environ.get("PULP_NODAL_ROM"):
        print("SKIP PULP_NODAL_ROM unset")
        return 77
    scratch = Path(args.scratch)
    shutil.rmtree(scratch, ignore_errors=True)
    presets = scratch / "presets"
    subprocess.run([args.fixture_writer, "--write-fixture", str(presets)], check=True)
    env = dict(os.environ, PULP_NODAL_PRESET_DIR=str(presets), PULP_AU_FACTORY="NativeNodalRmlProofAUFactory",
               PULP_AU_SUBTYPE="Nnrl", PULP_AU_PM_MIDI_BANK="5", TUS_DATA_FOLDER=str(scratch / "user") + "/",
               PULP_NODAL_PM_CONFIG_PATH=str(scratch / "pm-config"), PULP_GUI_PROBE_PM=str(scratch / "probe"),
               PULP_NODAL_EDITOR_SCALE_PATH=str(scratch / "editor-scale.v1"))
    env.pop("DYLD_LIBRARY_PATH", None)
    run = subprocess.run([args.probe, args.au, "--regions"], env=env, capture_output=True, text=True, timeout=280)
    for line in run.stdout.splitlines():
        if line.startswith("AU_"):
            print(line)
    if run.returncode != 0:
        sys.stderr.write(run.stderr[-3000:])
    return run.returncode


if __name__ == "__main__":
    sys.exit(main())
