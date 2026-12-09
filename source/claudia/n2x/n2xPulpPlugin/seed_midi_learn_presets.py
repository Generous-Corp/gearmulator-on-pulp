#!/usr/bin/env python3
"""Writes the MIDI Learn files the Settings probe starts from into
<data>/The Usual Suspects/NodalRed2x/config/midilearn: the default mappings
(__default.json, two mappings) and one saved preset (Alt.json, one mapping),
in the original's preset JSON."""

import json
import sys
from pathlib import Path


def mapping(kind, controller, param, channel=255, part=255):
    return {"type": kind, "mode": "Absolute", "channel": channel, "part": part, "controller": controller,
            "nrpn": 0, "paramName": param, "feedbackTargets": 0, "invert": False}


def seed(data: Path) -> None:
    folder = data / "The Usual Suspects" / "NodalRed2x" / "config" / "midilearn"
    folder.mkdir(parents=True, exist_ok=True)
    default = {"name": "__default", "version": 1, "defaultFeedbackTargets": 0,
               "mappings": [mapping("ControlChange", 21, "Lfo1Level"), mapping("PitchBend", 0, "Lfo1Rate", channel=2)]}
    alt = {"name": "Alt", "version": 1, "defaultFeedbackTargets": 0,
           "mappings": [mapping("ControlChange", 74, "Lfo1Rate", part=1)]}
    (folder / "__default.json").write_text(json.dumps(default, indent=2))
    (folder / "Alt.json").write_text(json.dumps(alt, indent=2))


if __name__ == "__main__":
    seed(Path(sys.argv[1]))
