#!/usr/bin/env python3
"""Emit authorized Nodal page and page-tab sprites as C++ data."""
from __future__ import annotations

import argparse
from pathlib import Path


def emit(name: str, data: bytes) -> str:
    values = ",".join(f"0x{byte:02x}" for byte in data)
    return f"inline constexpr std::uint8_t {name}[] = {{{values}}};\n"


def main() -> int:
    ap = argparse.ArgumentParser()
    for name in ("main_panel", "browser_panel", "perf_panel", "main_tab", "browser_tab", "perf_tab", "h_slider"):
        ap.add_argument(f"--{name.replace('_', '-')}", type=Path, required=True)
    ap.add_argument("--output", type=Path, required=True)
    args = ap.parse_args()
    names = ("main_panel", "browser_panel", "perf_panel", "main_tab", "browser_tab", "perf_tab", "h_slider")
    body = "#pragma once\n#include <cstddef>\n#include <cstdint>\nnamespace pulp_importer_native_nodal {\n"
    for name in names:
        body += emit("kNodal" + "".join(part.title() for part in name.split("_")) + "Png", getattr(args, name).read_bytes())
        body += f"inline constexpr std::size_t kNodal{''.join(part.title() for part in name.split('_'))}PngSize = sizeof(kNodal{''.join(part.title() for part in name.split('_'))}Png);\n"
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(body + "}\n")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
