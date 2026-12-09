#!/usr/bin/env python3
"""The Settings window with real events (native_nodal_au_browser_probe --settings): opened
from the general menu's "Settings...", its categories, the GUI page's scales (to 400 %) and
renderer toggle, the DSP & Audio controls, the MIDI Learn page (from seeded presets), the advanced-options confirmation, Esc and the X button, and the shared
settings file. Needs PULP_NODAL_ROM; skips (77) without it."""

import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("probe")
    ap.add_argument("au")
    ap.add_argument("--scratch", required=True)
    args = ap.parse_args()
    if not os.environ.get("PULP_NODAL_ROM"):
        print("SKIP PULP_NODAL_ROM unset")
        return 77
    scratch = Path(args.scratch)
    shutil.rmtree(scratch, ignore_errors=True)
    scratch.mkdir(parents=True)
    env = dict(os.environ, PULP_AU_FACTORY="NativeNodalRmlProofAUFactory", PULP_AU_SUBTYPE="Nnrl",
               TUS_DATA_FOLDER=str(scratch / "user") + "/",
               PULP_NODAL_PM_CONFIG_PATH=str(scratch / "patchmanager-ui.v1"),
               PULP_GUI_PROBE_PM=str(scratch / "probe"),
               PULP_NODAL_EDITOR_SCALE_PATH=str(scratch / "editor-scale.v1"))
    env.pop("DYLD_LIBRARY_PATH", None)
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    from seed_midi_learn_presets import seed
    seed(scratch / "user")
    run = subprocess.run([args.probe, args.au, "--settings"], env=env, capture_output=True,
                         text=True, timeout=280)
    for line in run.stdout.splitlines():
        if line.startswith("AU_"):
            print(line)
    if run.returncode != 0:
        sys.stderr.write(run.stderr[-3000:])
    return run.returncode


if __name__ == "__main__":
    sys.exit(main())
