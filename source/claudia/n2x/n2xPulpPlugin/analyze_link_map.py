#!/usr/bin/env python3
"""Attribute file-backed Mach-O linker-map symbol bytes to input objects.

This is a linked-symbol accounting tool, not an archive-size estimator. It
excludes zerofill sections and reports section padding separately. LINKEDIT
is reported from the executable's Mach-O segment commands, not this map.
"""

import argparse
from collections import defaultdict
from pathlib import Path
import re


def category(path: str) -> str:
    if "libdawn_combined.a(" in path:
        return "Dawn"
    if "/external/skia-build/" in path:
        return "Skia and Skia dependencies"
    if "/Code/gearmulator-" in path:
        return "Gearmulator emulator core"
    if "native_nodal_processor.cpp.o" in path:
        return "Native Nodal editor and bridge"
    if "pulp_font_data_" in path:
        return "Embedded DSEG7 font"
    if "pulp_font_register_" in path:
        return "Pulp font registration"
    if "/src/pulp/" in path or "pulp_mac_objc_cluster" in path:
        return "Pulp source objects"
    if "/lib/libpulp-" in path:
        return "Pulp static libraries"
    if "au_v2_entry.cpp.o" in path or "control_shipping_marker" in path:
        return "Native AU glue"
    if "/lib/lib" in path:
        return "Other static libraries"
    return "Linker, SDK and others"


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("map", type=Path, help="Apple ld -map output")
    args = parser.parse_args()
    lines = args.map.read_text().splitlines()
    object_start = lines.index("# Object files:") + 1
    section_start = lines.index("# Sections:")
    symbol_start = lines.index("# Symbols:")

    objects = {}
    for line in lines[object_start:section_start]:
        if match := re.match(r"\[\s*(\d+)\] (.+)", line):
            objects[int(match[1])] = match[2]

    sections = []
    for line in lines[section_start + 2 : symbol_start]:
        if match := re.match(
            r"0x([0-9A-F]+)\s+0x([0-9A-F]+)\s+(\S+)\s+(\S+)", line
        ):
            address = int(match[1], 16)
            sections.append(
                (address, address + int(match[2], 16), match[3], match[4])
            )

    zerofill = {"__bss", "__common", "__thread_bss"}
    totals = defaultdict(int)
    archives = defaultdict(int)
    mapped_bytes = 0
    for line in lines[symbol_start + 2 :]:
        match = re.match(r"0x([0-9A-F]+)\s+0x([0-9A-F]+)\s+\[\s*(\d+)\] ", line)
        if not match:
            continue
        address, size, object_id = int(match[1], 16), int(match[2], 16), int(match[3])
        section = next(
            (entry for entry in sections if entry[0] <= address < entry[1]), None
        )
        if section is None or section[3] in zerofill:
            continue
        path = objects[object_id]
        totals[category(path)] += size
        archive = re.search(r"/(lib[^/]+\.a)\(", path)
        archives[archive[1] if archive else path.split("/")[-1]] += size
        mapped_bytes += size

    section_bytes = sum(
        high - low for low, high, _, name in sections if name not in zerofill
    )
    print(f"file-backed section bytes: {section_bytes:,}")
    print(f"attributed symbol bytes: {mapped_bytes:,}")
    print(f"section padding and unassigned bytes: {section_bytes - mapped_bytes:,}")
    print("categories (bytes, share of attributed symbols):")
    for name, size in sorted(totals.items(), key=lambda item: -item[1]):
        print(f"{size:>12,} {size / mapped_bytes:>7.2%} {name}")
    print("largest linked archives and objects:")
    for name, size in sorted(archives.items(), key=lambda item: -item[1])[:20]:
        print(f"{size:>12,} {name}")


if __name__ == "__main__":
    main()
