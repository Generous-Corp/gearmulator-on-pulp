#!/usr/bin/env python3
"""Fail when an upstream source that the port's regions, locks, links, clipboard and menus mirror
changes: a fork bump must review nodal_param_regions.hpp and its receipts first, then re-pin
upstream_region_sources.json."""
import hashlib, json, sys
from pathlib import Path

pins = json.loads((Path(__file__).with_name("upstream_region_sources.json")).read_text())
root = Path(sys.argv[1]) / "source"
bad = []
for name, want in pins["files"].items():
    path = root / name
    got = hashlib.sha256(path.read_bytes()).hexdigest() if path.is_file() else "missing"
    if got != want:
        bad.append(f"{name}: {got[:12]} != {want[:12]}")
if bad:
    print("upstream region sources changed (pinned at %s):" % pins["fork_sha"], *bad, sep="\n  ")
    sys.exit(1)
print("upstream region sources match the pin at", pins["fork_sha"])
