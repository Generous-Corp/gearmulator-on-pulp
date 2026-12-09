#!/usr/bin/env python3
"""Check Performance menu and toggle hit routes through the Cocoa CLAP editor."""

from __future__ import annotations

import argparse
import json
import os
from pathlib import Path

from test_gui_routes import MANIFEST, run_case


ROOT = Path(__file__).parent


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("probe", type=Path)
    parser.add_argument("clap", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)

    main_controls = json.loads(MANIFEST.read_text())["controls"]
    performance_controls = json.loads(
        (ROOT / "nodal_performance_manifest.json").read_text())["controls"]
    ids = {item["id"]: 100 + len(main_controls) + index
           for index, item in enumerate(performance_controls)}

    # The probe's source-design coordinates include the page inset. Clicking
    # the geometric center of these narrow menu overlays misses the hit region
    # at the fitted 960x506 size; these points are inside the visible chrome.
    os.environ["PULP_GUI_PROBE_PAGE"] = "2"
    baseline = run_case(args.probe, args.clap, args.output, "baseline")

    cases = (
        ("midi_channel_a", "250,155;150,325", "perf_midi_channel_a", 2),
        ("midi_channel_b", "660,155;560,325", "perf_midi_channel_b", 2),
        ("midi_channel_c", "1075,155;975,325", "perf_midi_channel_c", 2),
        ("midi_channel_d", "1490,155;1390,325", "perf_midi_channel_d", 2),
        ("filter_trigger_a", "104,283", "perf_filter_trigger_a", 1),
        ("split_point", "1970,413;1900,475", "perf_split_point", 54),
    )
    for name, clicks, control, expected in cases:
        saved = run_case(args.probe, args.clap, args.output, name, clicks=clicks)
        param_id = ids[control]
        actual = saved.get(param_id)
        if actual != expected or baseline.get(param_id) == actual:
            raise AssertionError(
                f"{name}: parameter {param_id} expected changed value "
                f"{expected}, got {actual} (baseline {baseline.get(param_id)})")
    # Open representative live ComboBoxes and verify the labels exposed by
    # the actual Cocoa popup.  State changes alone cannot catch a menu that
    # shows raw enum indices or an off-by-one MIDI channel display.
    label_cases = (
        ("midi_channel_a_labels", "250,155;150,325", "perf_midi_channel_a",
         [str(i) for i in range(1, 17)] + ["Off"]),
        ("split_point_labels", "1970,413;1900,475", "perf_split_point",
         ["C-2", "C#-2", "D-2", "D#-2", "E-2"]),
    )
    for name, clicks, control, expected_prefix in label_cases:
        labels_path = args.output / f"{name}.labels"
        # The probe appends one tab-delimited record when the menu opens.
        env_path = str(labels_path)
        previous = os.environ.get("PULP_GUI_PROBE_COMBO_LABELS")
        os.environ["PULP_GUI_PROBE_COMBO_LABELS"] = env_path
        try:
            run_case(args.probe, args.clap, args.output, name, clicks=clicks)
        finally:
            if previous is None:
                os.environ.pop("PULP_GUI_PROBE_COMBO_LABELS", None)
            else:
                os.environ["PULP_GUI_PROBE_COMBO_LABELS"] = previous
        records = labels_path.read_text().splitlines() if labels_path.exists() else []
        matching = [line for line in records if line.startswith(control + "\t")]
        if not matching:
            raise AssertionError(f"{name}: no live label receipt for {control}")
        labels = matching[-1].split("\t", 1)[1].split("|")
        if labels[:len(expected_prefix)] != expected_prefix:
            raise AssertionError(f"{name}: labels begin {labels[:5]!r}")
        if control == "perf_midi_channel_a" and labels[-1] != "Off":
            raise AssertionError(f"{name}: final MIDI label is {labels[-1]!r}")
    print(f"native Nodal Performance GUI routes: PASS ({len(cases)} controls)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
