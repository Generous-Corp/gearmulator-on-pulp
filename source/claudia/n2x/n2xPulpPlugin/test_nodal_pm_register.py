#!/usr/bin/env python3
"""nodal_pm_register_folder adds a preset folder to a scratch patch database
once, through the database code, and resolves the database folder the way the
plug-in does (TUS_DATA_FOLDER)."""

from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys


def single(program: int, name: str) -> bytes:
    # F0, Clavia, device, N2x, single dump bank A, program, 66 parameters as nibbles, name, F7
    return bytes([0xF0, 0x33, 0x0F, 0x04, 0x01, program]) + bytes(132) + name.ljust(10).encode() + b"\xF7"


def run(tool: str, *args: str, env: dict[str, str] | None = None) -> subprocess.CompletedProcess:
    return subprocess.run([tool, *args], capture_output=True, text=True, timeout=30, env=env)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("tool")
    ap.add_argument("--scratch", required=True)
    args = ap.parse_args()
    scratch = Path(args.scratch)
    shutil.rmtree(scratch, ignore_errors=True)
    presets = scratch / "presets"
    presets.mkdir(parents=True)
    (presets / "bank.syx").write_bytes(single(0, "Alpha") + single(1, "Beta") + single(2, "Gamma"))
    failures = []

    def check(cond: bool, what: str) -> None:
        if not cond:
            failures.append(what)
            print("FAIL:", what)

    db = scratch / "db"
    first = run(args.tool, str(presets), "--data-folder", str(db))
    check(first.returncode == 0 and first.stdout.split()[:2] == ["registered", "3"], f"first run: {first.stdout!r} {first.stderr!r}")
    second = run(args.tool, str(presets), "--data-folder", str(db))
    check(second.returncode == 0 and second.stdout.split()[:2] == ["present", "3"], f"second run: {second.stdout!r} {second.stderr!r}")
    raw = (db / "patchmanagerdb.json").read_text()
    names = [d.get("name") for d in json.loads(raw).get("datasources", [])]
    check(names == [str(presets)], f"one data source, named as the original names it: {names}")

    # the same folder spelled with a trailing separator is the same data source
    slash = run(args.tool, str(presets) + "/", "--data-folder", str(db))
    check(slash.returncode == 0 and slash.stdout.split()[:1] == ["present"], f"trailing separator: {slash.stdout!r}")
    names = [d.get("name") for d in json.loads((db / "patchmanagerdb.json").read_text()).get("datasources", [])]
    check(names == [str(presets)], f"still one data source: {names}")

    # a MIDI bank for the folder, through the database: written to the json, kept on re-registration
    banked = run(args.tool, str(presets), "--data-folder", str(db), "--midi-bank", "5")
    raw = json.loads((db / "patchmanagerdb.json").read_text())
    check(banked.returncode == 0 and banked.stdout.split()[:1] == ["present"], f"midi bank run: {banked.stdout!r} {banked.stderr!r}")
    check(raw.get("midiBankAssignments") not in (None, [], {}) and "5" in json.dumps(raw.get("midiBankAssignments")),
          f"midi bank assignment in the json: {raw.get('midiBankAssignments')}")
    again = run(args.tool, str(presets), "--data-folder", str(db))
    raw2 = json.loads((db / "patchmanagerdb.json").read_text())
    check(again.returncode == 0 and raw2.get("midiBankAssignments") == raw.get("midiBankAssignments"),
          "registering again keeps the assignment")

    # the database folder of the plug-in, below TUS_DATA_FOLDER
    env = dict(os.environ, TUS_DATA_FOLDER=str(scratch / "user") + "/")
    third = run(args.tool, str(presets), env=env)
    expected = scratch / "user" / "The Usual Suspects" / "NodalRed2x" / "patchmanager"
    check(third.returncode == 0 and (expected / "patchmanagerdb.json").is_file(), f"TUS_DATA_FOLDER run: {third.stdout!r} {third.stderr!r}")

    # control: a path that is not a folder is refused and registers nothing
    missing = run(args.tool, str(scratch / "nope"), "--data-folder", str(scratch / "db2"))
    check(missing.returncode == 1 and not (scratch / "db2" / "patchmanagerdb.json").exists(), "missing folder refused")

    print("PASS" if not failures else f"FAIL ({len(failures)})")
    return 0 if not failures else 1


if __name__ == "__main__":
    sys.exit(main())
