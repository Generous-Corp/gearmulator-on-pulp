#!/usr/bin/env python3
"""Check that typing in Browser tree search does not change patch navigation."""

from __future__ import annotations

import argparse
import os
from pathlib import Path
import struct
import subprocess
import tempfile


def parameters(path: Path) -> dict[int, float]:
    data = path.read_bytes()
    if len(data) < 12 or data[:4] not in (b"PLST", b"PULP"):
        raise AssertionError("invalid probe state")
    header_size = 12 if data[:4] == b"PULP" else 28
    count_offset = 8 if data[:4] == b"PULP" else 24
    count = struct.unpack_from("<I", data, count_offset)[0]
    if len(data) < header_size + count * 8:
        raise AssertionError("incomplete probe state")
    return {param: value for param, value in
            (struct.unpack_from("<If", data, header_size + i * 8) for i in range(count))}


def run(probe: Path, clap: Path, presets: Path, output: Path,
        name: str, *, search_point: str = "") -> dict[int, float]:
    state = output / f"{name}.state"
    env = os.environ.copy()
    env.update(PULP_NODAL_PRESET_DIR=str(presets),
               PULP_GUI_PROBE_PAGE="1",
               PULP_GUI_PROBE_SOURCE_ROW="2",
               PULP_GUI_PROBE_STATE_PATH=str(state))
    if search_point:
        env["PULP_GUI_PROBE_CLICKS"] = search_point
        env["PULP_GUI_PROBE_TEXT"] = "NoSuchTreeEntry"
    if name != "no_selection":
        # First visible User Bank patch card, after any tree-search input.
        env["PULP_GUI_PROBE_POST_ROW"] = "0"
    with (output / f"{name}.log").open("wb") as log:
        subprocess.run([str(probe), str(clap)], env=env, stdout=log,
                       stderr=subprocess.STDOUT, timeout=120, check=True)
    return parameters(state)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("probe", type=Path)
    parser.add_argument("clap", type=Path)
    parser.add_argument("catalog_probe", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="nodal-browser-tree-search-") as tmp:
        root = Path(tmp)
        presets = root / "presets"
        presets.mkdir()
        subprocess.run([str(args.catalog_probe), "--write-fixture", str(presets)],
                       check=True, timeout=30)
        before = run(args.probe, args.clap, presets, root, "no_selection")
        selected = run(args.probe, args.clap, presets, root, "selected")
        assert selected != before, "fixture patch click did not change state"
        for name, point in (("source_search", "200,820"),
                            ("tag_search", "750,820")):
            result = run(args.probe, args.clap, presets, root, name,
                         search_point=point)
            assert result == selected, (
                f"{name} changed the patch result or selection", result, selected)
    print("native Nodal Browser tree-search navigation: PASS")


if __name__ == "__main__":
    main()
