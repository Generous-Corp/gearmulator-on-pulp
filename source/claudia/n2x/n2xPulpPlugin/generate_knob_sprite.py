#!/usr/bin/env python3
"""Emit an authorized Nodal knob sprite PNG as a C++ byte array."""
from __future__ import annotations

import argparse
from pathlib import Path


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--input", type=Path, required=True)
    ap.add_argument("--output", type=Path, required=True)
    args = ap.parse_args()
    data = args.input.read_bytes()
    values = ",".join(f"0x{byte:02x}" for byte in data)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(
        "#pragma once\n"
        "#include <cstddef>\n"
        "#include <cstdint>\n"
        "namespace pulp_importer_native_nodal {\n"
        f"inline constexpr std::uint8_t kNodalKnobSpritePng[] = {{{values}}};\n"
        "inline constexpr std::size_t kNodalKnobSpritePngSize = sizeof(kNodalKnobSpritePng);\n"
        "}\n"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
