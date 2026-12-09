#!/usr/bin/env python3
"""Embed the authorized Nodal background for the cached native canvas path."""
from __future__ import annotations
import argparse
from pathlib import Path

def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument('--skin-dir', type=Path, required=True)
    ap.add_argument('--output', type=Path, required=True)
    args = ap.parse_args()
    data = (args.skin_dir / 'background.png').read_bytes()
    values = ','.join(f'0x{byte:02x}' for byte in data)
    header = (
        '#pragma once\n#include <cstddef>\n#include <cstdint>\n'
        'namespace pulp_importer_native_nodal {\n'
        'inline constexpr const char kNodalSkinSvg[] = '
        '"<svg xmlns=\\"http://www.w3.org/2000/svg\\" width=\\"840\\" '
        'height=\\"442\\" viewBox=\\"0 0 840 442\\"/>";\n'
        f'inline constexpr std::uint8_t kNodalBackgroundPng[] = {{{values}}};\n'
        'inline constexpr std::size_t kNodalBackgroundPngSize = '
        'sizeof(kNodalBackgroundPng);\n}\n'
    )
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(header)
    return 0

if __name__ == '__main__':
    raise SystemExit(main())
