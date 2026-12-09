#!/usr/bin/env python3
"""Exercise the original skin's root-footer knobs across all three pages."""

from __future__ import annotations

import argparse
import json
from pathlib import Path

from test_gui_routes import run_case


ROOT = Path(__file__).resolve().parent


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("probe", type=Path)
    parser.add_argument("clap", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)

    ui = json.loads((ROOT / "nodal_ui_manifest.json").read_text())["controls"]
    performance = json.loads(
        (ROOT / "nodal_performance_manifest.json").read_text())["controls"]
    ids = {item["id"]: 100 + index for index, item in enumerate(ui)}
    detune_id = 100 + len(ui) + next(
        index for index, item in enumerate(performance)
        if item["id"] == "perf_unison_detune")

    # Source design coordinates. Portamento and Detune are root children in
    # n2xTrancy.rml, so switching the central page must not remove either hit
    # region or revert its visible sprite to the baked background state.
    pages = {"main": "", "browser": "1934,930", "performance": "2118,930"}
    for page, click in pages.items():
        values = run_case(args.probe, args.clap, args.output, page,
                          clicks=click, drags="771,1016,836;948,1016,836")
        assert values[ids["portamento"]] > 0, (page, "portamento", values[ids["portamento"]])
        assert values[detune_id] == 8, (page, "detune", values[detune_id])

    mapped = run_case(args.probe, args.clap, args.output, "browser_vm_map",
                      clicks="76,1106;1934,930",
                      drags="771,1016,836;948,1016,836")
    assert mapped[ids["portamento"]] == 0, mapped[ids["portamento"]]
    assert mapped[ids["portamento_sens"]] > 0, mapped[ids["portamento_sens"]]
    assert mapped[detune_id] == 8, mapped[detune_id]
    print("native Nodal footer knobs on Main/Browser/Performance: PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
