#!/usr/bin/env python3
"""Generate the native performance-page control table from its source manifest."""
from __future__ import annotations

import argparse
import json
from pathlib import Path

ROOT = Path(__file__).resolve().parent
SOURCE = ROOT / "nodal_performance_manifest.json"

ap = argparse.ArgumentParser()
ap.add_argument("--output", type=Path, default=ROOT / "nodal_performance_manifest.hpp")
ap.add_argument("--check", action="store_true")
args = ap.parse_args()

data = json.loads(SOURCE.read_text())
controls = data["controls"]
assert data["schema_version"] == 1
assert len(controls) == 71
assert len({c["id"] for c in controls}) == len(controls)

def q(value: str) -> str:
    return '"' + value.replace('\\', '\\\\').replace('"', '\\"') + '"'

lines = [
    "#pragma once", "#include <array>", "#include <cstdint>", "",
    "namespace pulp_importer_native_nodal {",
    "struct NodalPerformanceSpec { const char* id; const char* label; const char* kind; const char* route; const char* options; float min_value; float max_value; float step; float default_value; int option_count; float x; float y; float w; float h; };",
    f"inline constexpr std::array<NodalPerformanceSpec, {len(controls)}> kNodalPerformanceManifest{{{{",
]
for c in controls:
    options = "|".join(c.get("options", []))
    lines.append("    {%s, %s, %s, %s, %s, %.1ff, %.1ff, %.1ff, %.1ff, %d, %.1ff, %.1ff, %.1ff, %.1ff}," % (
        q(c["id"]), q(c["label"]), q(c["kind"]), q(c["route"]), q(options),
        float(c["min"]), float(c["max"]), float(c["step"]), float(c["default"]), int(c.get("option_count", 0)),
        float(c["source_x"]), float(c["source_y"]), float(c["source_w"]), float(c["source_h"])))
lines += ["}};", f"static_assert(kNodalPerformanceManifest.size() == {len(controls)});", "}  // namespace pulp_importer_native_nodal", ""]
generated = "\n".join(lines)
if args.check:
    if args.output.read_text() != generated:
        raise SystemExit("FAIL: nodal_performance_manifest.hpp is stale; run generator")
    print(f"performance manifest check: PASS ({len(controls)} controls)")
else:
    args.output.write_text(generated)
    print(f"generated {args.output} ({len(controls)} controls)")
