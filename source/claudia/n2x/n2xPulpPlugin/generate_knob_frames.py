#!/usr/bin/env python3
"""Expand the authored vertical Nodal knob strips into RmlUi frame assets."""

from __future__ import annotations

import argparse
from pathlib import Path

try:
    from PIL import Image
except ImportError as exc:
    raise SystemExit("Pillow is required to expand authored Nodal PNG strips") from exc


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--input", type=Path, required=True)
    parser.add_argument("--sensitive-input", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--frames", type=int, default=128)
    args = parser.parse_args()
    for source in (args.input, args.sensitive_input):
        if not source.is_file():
            raise SystemExit(f"knob strip is missing: {source}")
    args.output.mkdir(parents=True, exist_ok=True)
    for old in args.output.glob("knob_big*.png"):
        old.unlink()
    for index in range(args.frames):
        for source, prefix in ((args.input, "knob_big_"), (args.sensitive_input, "knob_big_sens_")):
            destination = args.output / f"{prefix}{index:03d}.png"
            with Image.open(source) as image:
                image.crop((0, index * 113, 113, (index + 1) * 113)).save(destination)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
