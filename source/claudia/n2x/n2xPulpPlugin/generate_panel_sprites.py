#!/usr/bin/env python3
"""Emit the two authorized Nodal LFO2 conditional panel images as C++ data."""
from __future__ import annotations

import argparse
from pathlib import Path


def array(name: str, data: bytes) -> str:
    values = ",".join(f"0x{byte:02x}" for byte in data)
    return f"inline constexpr std::uint8_t {name}[] = {{{values}}};\n"


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--lfo2", type=Path, required=True)
    ap.add_argument("--arp", type=Path, required=True)
    ap.add_argument("--arp-hold", type=Path, required=True)
    ap.add_argument("--output", type=Path, required=True)
    args = ap.parse_args()
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(
        "#pragma once\n"
        "#include <cstddef>\n"
        "#include <cstdint>\n"
        "namespace pulp_importer_native_nodal {\n"
        + array("kNodalLfo2PanelPng", args.lfo2.read_bytes())
        + "inline constexpr std::size_t kNodalLfo2PanelPngSize = sizeof(kNodalLfo2PanelPng);\n"
        + array("kNodalArpPanelPng", args.arp.read_bytes())
        + "inline constexpr std::size_t kNodalArpPanelPngSize = sizeof(kNodalArpPanelPng);\n"
        + array("kNodalArpHoldPng", args.arp_hold.read_bytes())
        + "inline constexpr std::size_t kNodalArpHoldPngSize = sizeof(kNodalArpHoldPng);\n"
        + "}\n"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
