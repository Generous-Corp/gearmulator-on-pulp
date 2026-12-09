#!/usr/bin/env python3
"""A right-click on a parameter control leaves the editor scale alone, and one on
an empty area opens the scale menu: the pick resizes the editor, persists, and is
the size the next editor opens at (native_nodal_au_browser_probe --editor-scale).
Needs PULP_NODAL_ROM; skips (77) without it."""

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
    # the scale is kept in the product's shared settings file under the data folder: a fresh one
    env = dict(os.environ, PULP_AU_FACTORY="NativeNodalRmlProofAUFactory", PULP_AU_SUBTYPE="Nnrl",
               TUS_DATA_FOLDER=str(scratch / "user") + "/",
               PULP_NODAL_EDITOR_SCALE_PATH=str(scratch / "editor-scale.v1"))
    env.pop("DYLD_LIBRARY_PATH", None)
    run = subprocess.run([args.probe, args.au, "--editor-scale"], env=env, capture_output=True,
                         text=True, timeout=240)
    for line in run.stdout.splitlines():
        if line.startswith("AU_"):
            print(line)
    if run.returncode != 0:
        sys.stderr.write(run.stderr[-3000:])
    return run.returncode


if __name__ == "__main__":
    sys.exit(main())
