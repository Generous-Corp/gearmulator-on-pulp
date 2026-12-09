#!/usr/bin/env python3
"""Emit the authorized two-state Nodal round-button sprite as C++ data."""
from __future__ import annotations

import argparse
from pathlib import Path


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--input", type=Path, required=True)
    ap.add_argument("--black", type=Path, required=True)
    ap.add_argument("--red", type=Path, required=True)
    ap.add_argument("--panic", type=Path, required=True)
    for part in "abcd":
        ap.add_argument(f"--part-{part}", type=Path, required=True)
    ap.add_argument("--output", type=Path, required=True)
    args = ap.parse_args()
    data = args.input.read_bytes()
    values = ",".join(f"0x{byte:02x}" for byte in data)
    black_values = ",".join(f"0x{byte:02x}" for byte in args.black.read_bytes())
    red_values = ",".join(f"0x{byte:02x}" for byte in args.red.read_bytes())
    panic_values = ",".join(f"0x{byte:02x}" for byte in args.panic.read_bytes())
    part_values = {
        part: ",".join(f"0x{byte:02x}" for byte in getattr(args, f"part_{part}").read_bytes())
        for part in "abcd"
    }
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(
        "#pragma once\n"
        "#include <cstddef>\n"
        "#include <cstdint>\n"
        "namespace pulp_importer_native_nodal {\n"
        f"inline constexpr std::uint8_t kNodalButtonSpritePng[] = {{{values}}};\n"
        "inline constexpr std::size_t kNodalButtonSpritePngSize = sizeof(kNodalButtonSpritePng);\n"
        f"inline constexpr std::uint8_t kNodalBlackButtonPng[] = {{{black_values}}};\n"
        "inline constexpr std::size_t kNodalBlackButtonPngSize = sizeof(kNodalBlackButtonPng);\n"
        f"inline constexpr std::uint8_t kNodalRedButtonPng[] = {{{red_values}}};\n"
        "inline constexpr std::size_t kNodalRedButtonPngSize = sizeof(kNodalRedButtonPng);\n"
        f"inline constexpr std::uint8_t kNodalPanicButtonPng[] = {{{panic_values}}};\n"
        "inline constexpr std::size_t kNodalPanicButtonPngSize = sizeof(kNodalPanicButtonPng);\n"
        + "".join(
            f"inline constexpr std::uint8_t kNodalPart{part.upper()}ButtonPng[] = {{{part_values[part]}}};\n"
            f"inline constexpr std::size_t kNodalPart{part.upper()}ButtonPngSize = sizeof(kNodalPart{part.upper()}ButtonPng);\n"
            for part in "abcd"
        )
        + "}\n"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
