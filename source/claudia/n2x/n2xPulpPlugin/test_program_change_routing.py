#!/usr/bin/env python3
"""MIDI-bank program changes reach the patch manager with no editor open: a
scratch database whose preset folder has MIDI bank 5 assigned (through the
database code), then bank select + program change into the production CLAP.
Needs PULP_NODAL_ROM; skips (77) without it."""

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
    ap.add_argument("register_tool")
    ap.add_argument("clap")
    ap.add_argument("--scratch", required=True)
    # Also drive the AU: the browser probe's --program-change mode registers
    # the same fixture with the MIDI bank and sends bank select + program
    # change through MusicDeviceMIDIEvent with no editor.
    ap.add_argument("--au-probe")
    ap.add_argument("--au")
    args = ap.parse_args()
    if not os.environ.get("PULP_NODAL_ROM"):
        print("SKIP PULP_NODAL_ROM unset")
        return 77
    scratch = Path(args.scratch)
    shutil.rmtree(scratch, ignore_errors=True)
    presets = scratch / "presets"
    subprocess.run([args.probe, "--write-fixture", str(presets)], check=True)
    user = scratch / "user"
    db = user / "The Usual Suspects" / "NodalRed2x" / "patchmanager"
    subprocess.run([args.register_tool, str(presets), "--data-folder", str(db), "--midi-bank", "5"], check=True)
    env = dict(os.environ, TUS_DATA_FOLDER=str(user) + "/", PULP_NODAL_PRESET_DIR=str(presets),
               PULP_PM_MIDI_BANK="5", PULP_NODAL_PM_CONFIG_PATH=str(scratch / "pm-config"))
    env.pop("DYLD_LIBRARY_PATH", None)
    run = subprocess.run([args.probe, args.clap], env=env, capture_output=True, text=True, timeout=120)
    sys.stdout.write(run.stdout)
    sys.stderr.write(run.stderr[-4000:])
    if run.returncode or not (args.au_probe and args.au):
        return run.returncode
    au_env = dict(os.environ, TUS_DATA_FOLDER=str(scratch / "au-user") + "/",
                  PULP_NODAL_PRESET_DIR=str(presets), PULP_AU_PM_MIDI_BANK="5",
                  PULP_NODAL_PM_CONFIG_PATH=str(scratch / "au-pm-config"),
                  PULP_AU_FACTORY="NativeNodalRmlProofAUFactory", PULP_AU_SUBTYPE="Nnrl")
    au_env.pop("DYLD_LIBRARY_PATH", None)
    au = subprocess.run([args.au_probe, args.au, "--program-change"], env=au_env,
                        capture_output=True, text=True, timeout=200)
    sys.stdout.write("\n".join(l for l in au.stdout.splitlines() if l.startswith("AU_")) + "\n")
    sys.stderr.write(au.stderr[-4000:])
    return au.returncode


if __name__ == "__main__":
    sys.exit(main())
