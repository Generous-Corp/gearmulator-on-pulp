#!/usr/bin/env python3
"""Check every visible Main choice row against the source RML valueOn order."""

from __future__ import annotations

import argparse
import json
from pathlib import Path

from test_gui_routes import MANIFEST, run_case


# Root-document click centers at 2275x1197. The first four controls live in
# page_1_main and include its (60, 60) origin. Subsequent rows have 37px pitch.
CHOICES = (
    ("lfo1_waveform", 257, 145, (4, 2, 0, 3, 1)),
    ("lfo1_dest", 408, 145, (4, 2, 0, 3, 1)),
    ("osc1_waveform", 779, 174, (3, 2, 1, 0)),
    ("osc2_waveform", 1196, 174, (2, 1, 0, 3)),
    ("mod_env_dest", 418, 706, (1, 2, 0)),
    ("filter_type", 2049, 464, (2, 1, 0, 3, 4, 5)),
    ("voice_mode", 553, 962, (2, 1, 0)),
    ("modwheel_dest", 1257, 973, (4, 2, 0, 3, 1)),
    ("octave_shift", 1088, 973, (0, 1, 2, 3, 4)),
)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("probe", type=Path)
    parser.add_argument("clap", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    controls = json.loads(MANIFEST.read_text())["controls"]
    ids = {item["id"]: 100 + index for index, item in enumerate(controls)}
    failures = []
    count = 0
    for name, x, first_y, values in CHOICES:
        for row, expected in enumerate(values):
            case = f"{name}_row_{row + 1}"
            state = run_case(args.probe, args.clap, args.output, case,
                             clicks=f"{x},{first_y + row * 37}")
            actual = state[ids[name]]
            count += 1
            if abs(actual - expected) > 0.001:
                failures.append(f"{case}: expected {expected}, got {actual:g}")
    if failures:
        raise AssertionError("choice row routing failed:\n" + "\n".join(failures))
    print(f"native Nodal choice rows: PASS ({count} rows, {len(CHOICES)} groups)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
