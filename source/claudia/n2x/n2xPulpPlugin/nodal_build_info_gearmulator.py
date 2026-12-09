#!/usr/bin/env python3
"""Record the Gearmulator checkout (N2X_ROOT) in a bundle's pulp-build-info.json.

The Pulp SDK writes pulp-build-info.json (product sha, SDK, build type) but
knows nothing about N2X_ROOT, the Gearmulator source the emulator and patch
database are compiled from. This adds:

  "gearmulator": {"source_git_sha": <HEAD of N2X_ROOT | "unknown">,
                  "dirty": <true | false | null>, "root": <N2X_ROOT>}

"unknown" (with dirty null) when N2X_ROOT is not a git checkout; the A/B
harness refuses a citable run of such a build. The file is rewritten only when
the content changes, before the bundle is signed and sealed.

  nodal_build_info_gearmulator.py merge <bundle> --n2x-root <dir>
  nodal_build_info_gearmulator.py check <bundle> --n2x-root <dir>   (exit 1 unless present and equal to N2X_ROOT's HEAD)
"""
from __future__ import annotations

import argparse
import json
import subprocess
import sys
from pathlib import Path


def gearmulator_state(root: Path) -> dict:
    def git(*args):
        r = subprocess.run(["git", "-C", str(root), *args], capture_output=True, text=True)
        return r.returncode, r.stdout.strip()
    rc, sha = git("rev-parse", "HEAD")
    if rc != 0 or len(sha) != 40:
        return {"source_git_sha": "unknown", "dirty": None, "root": str(root)}
    # Untracked files do not change what is compiled; tracked modifications do.
    rc, status = git("status", "--porcelain", "--untracked-files=no")
    return {"source_git_sha": sha, "dirty": bool(status) if rc == 0 else None, "root": str(root)}


def build_info_path(bundle: Path) -> Path:
    return bundle / "Contents" / "Resources" / "pulp-build-info.json"


def merge(bundle: Path, root: Path) -> int:
    path = build_info_path(bundle)
    if not path.exists():
        print(f"nodal_build_info_gearmulator: {path} missing (the SDK writes it first)", file=sys.stderr)
        return 1
    info = json.loads(path.read_text())
    state = gearmulator_state(root)
    if info.get("gearmulator") != state:
        info["gearmulator"] = state
        path.write_text(json.dumps(info, indent=2) + "\n")
    return 0


def check(bundle: Path, root: Path) -> int:
    path = build_info_path(bundle)
    info = json.loads(path.read_text()) if path.exists() else {}
    got = info.get("gearmulator", {})
    want = gearmulator_state(root)
    ok = got.get("source_git_sha") == want["source_git_sha"] and want["source_git_sha"] != "unknown"
    print(f"nodal_build_info_gearmulator: bundle={got.get('source_git_sha')} n2x_root={want['source_git_sha']} "
          f"dirty={got.get('dirty')} -> {'PASS' if ok else 'FAIL'}")
    return 0 if ok else 1


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("mode", choices=["merge", "check"])
    ap.add_argument("bundle", type=Path)
    ap.add_argument("--n2x-root", type=Path, required=True)
    a = ap.parse_args(argv)
    return merge(a.bundle, a.n2x_root) if a.mode == "merge" else check(a.bundle, a.n2x_root)


if __name__ == "__main__":
    sys.exit(main())
