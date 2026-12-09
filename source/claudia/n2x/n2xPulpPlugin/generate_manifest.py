#!/usr/bin/env python3
"""Generate the compile-time Nodal UI table from the declarative manifest."""
from __future__ import annotations
import json
from pathlib import Path
import sys
import argparse
import tempfile

ROOT = Path(__file__).resolve().parent
SOURCE = ROOT / "nodal_ui_manifest.json"

parser = argparse.ArgumentParser()
parser.add_argument("--output", type=Path, default=ROOT / "nodal_ui_manifest.hpp")
parser.add_argument("--check", action="store_true")
args = parser.parse_args()
DEST = args.output

data = json.loads(SOURCE.read_text())
controls = data["controls"]
assert data["schema_version"] == 1
assert len(controls) == 68
ids = [c["id"] for c in controls]
assert len(set(ids)) == len(ids), "duplicate control id"
assert all(c["kind"] in {"knob", "fader", "toggle", "dropdown"} for c in controls)
assert all(0 <= int(c["cc"]) <= 127 for c in controls)
by_cc = {}
for c in controls:
    by_cc.setdefault(int(c["cc"]), []).append(c)
for cc, entries in by_cc.items():
    if len(entries) > 1:
        aliases = [e for e in entries if e.get("alias_of")]
        routed = [e for e in entries if e.get("single_param") is not None]
        assert len(routed) == len(entries) or len(aliases) == len(entries) - 1, f"unclassified duplicate CC {cc}"

def q(value: str) -> str:
    return '"' + value.replace('\\', '\\\\').replace('"', '\\"') + '"'

lines = [
    "#pragma once", "#include <array>", "#include <cstdint>", "",
    "namespace pulp_importer_native_nodal {",
    "struct NodalUiSpec { const char* id; const char* label; const char* section; const char* kind; const char* options_csv; float default_value; uint8_t cc; int16_t single_param; int16_t value_min; int16_t value_max; float x; float y; float w; float h; };",
    f"inline constexpr std::array<NodalUiSpec, {len(controls)}> kNodalUiManifest{{{{",
]
for c in controls:
    lines.append("    {%s, %s, %s, %s, %s, %.1f, %d, %d, %d, %d, %.1ff, %.1ff, %.1ff, %.1ff}," %
                 (q(c["id"]), q(c["label"]), q(c["section"]), q(c["kind"]),
                  q(",".join(c.get("options", []))), float(c.get("default", 0.0)), int(c["cc"]), int(c.get("single_param", -1)), int(c.get("value_min", 0)), int(c.get("value_max", 127)), float(c["x"]), float(c["y"]), float(c["w"]), float(c["h"])))
lines += ["}};", "static_assert(kNodalUiManifest.size() == 68);", "}  // namespace pulp_importer_native_nodal", ""]
generated = "\n".join(lines)
if args.check:
    with tempfile.NamedTemporaryFile(mode="w", suffix=".hpp") as tmp:
        Path(tmp.name).write_text(generated)
        checked = (ROOT / "nodal_ui_manifest.hpp").read_text()
        if checked != generated:
            raise SystemExit("FAIL: nodal_ui_manifest.hpp is stale; run generate_manifest.py")
    print(f"manifest header check: PASS ({len(controls)} controls)")
else:
    DEST.write_text(generated)
    print(f"generated {DEST} ({len(controls)} controls)")

