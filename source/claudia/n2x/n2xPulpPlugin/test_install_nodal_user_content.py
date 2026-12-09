#!/usr/bin/env python3
"""tools/install_nodal_user_content.command on a scratch TUS_DATA_FOLDER: presets
land in the product's presets folder, which is added to the patch database once
through nodal_pm_register_folder; a second run changes no database byte; without
the register tool the installer fails and says so."""

from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys


def single(program: int, name: str) -> bytes:
    return bytes([0xF0, 0x33, 0x0F, 0x04, 0x01, program]) + bytes(132) + name.ljust(10).encode() + b"\xF7"


def digests(folder: Path) -> dict[str, str]:
    return {p.name: hashlib.sha256(p.read_bytes()).hexdigest() for p in sorted(folder.iterdir()) if p.is_file()}


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("installer")
    ap.add_argument("tool")
    ap.add_argument("--scratch", required=True)
    args = ap.parse_args()
    scratch = Path(args.scratch)
    shutil.rmtree(scratch, ignore_errors=True)
    content = scratch / "content"
    (content / "banks").mkdir(parents=True)
    (content / "banks" / "a.syx").write_bytes(single(0, "Alpha") + single(1, "Beta"))
    (content / "b.syx").write_bytes(single(2, "Gamma"))
    user = scratch / "user"
    product = user / "The Usual Suspects" / "NodalRed2x"
    env = {k: v for k, v in os.environ.items() if k not in ("NODAL_PM_REGISTER_FOLDER",)}
    env.update(TUS_DATA_FOLDER=str(user) + "/", HOME=str(scratch / "home"))
    failures: list[str] = []

    def check(cond: bool, what: str) -> None:
        if not cond:
            failures.append(what)
            print("FAIL:", what)

    def install(**extra: str) -> subprocess.CompletedProcess:
        return subprocess.run(["bash", args.installer, str(content)], capture_output=True, text=True,
                              timeout=60, env=dict(env, **extra))

    # without the register tool: the presets are installed, the run fails and says why
    missing = install()
    check(missing.returncode != 0 and "nodal_pm_register_folder not found" in missing.stderr,
          f"missing tool must fail loudly: rc={missing.returncode} {missing.stderr!r}")
    check(not (product / "patchmanager" / "patchmanagerdb.json").exists(), "nothing registered without the tool")

    first = install(NODAL_PM_REGISTER_FOLDER=args.tool)
    check(first.returncode == 0 and "Added to the patch browser" in first.stdout and "(3 patches)" in first.stdout,
          f"first install: rc={first.returncode} {first.stdout!r} {first.stderr!r}")
    presets = product / "presets"
    check(sorted(p.name for p in presets.iterdir()) == ["a.syx", "b.syx"], "presets in the product's presets folder")
    db = product / "patchmanager"
    db_json = db / "patchmanagerdb.json"
    sources = json.loads(db_json.read_text()).get("datasources", []) if db_json.is_file() else []
    check([(s.get("type"), s.get("name")) for s in sources] == [("folder", str(presets))],
          f"one folder source named as the original names it: {sources}")
    before = digests(db) if db.is_dir() else {}
    check("patchmanagerdb.cache" in before, f"the database wrote its cache too: {sorted(before)}")

    second = install(NODAL_PM_REGISTER_FOLDER=args.tool)
    check(second.returncode == 0 and "Already in the patch browser" in second.stdout,
          f"second install: {second.stdout!r} {second.stderr!r}")
    check(db.is_dir() and digests(db) == before, "a second install changes no database byte")
    check(not (scratch / "home" / "Documents").exists(), "nothing written below HOME/Documents")

    print("PASS" if not failures else f"FAIL ({len(failures)})")
    return 0 if not failures else 1


if __name__ == "__main__":
    sys.exit(main())
