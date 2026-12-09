#!/usr/bin/env python3
"""Guard the process-time manifest scans from accidental nesting.

The UI and performance manifests are independent parameter domains.  Scanning
the performance manifest from inside the UI loop multiplies its work by the UI
manifest size.  This source-level check targets the outgoing scan section of
the production ``process_outputs`` body (after patch requests); the function
also has an earlier, legitimate pair of snapshot-restore loops.
"""

from __future__ import annotations

from pathlib import Path
import re


SOURCE = Path(__file__).with_name("native_nodal_processor.cpp")
UI_LOOP = re.compile(r"for \(std::size_t i = 0; i < kNodalUiManifest\.size\(\); \+\+i\)")
PERF_LOOP = re.compile(
    r"for \(std::size_t i = 0; i < kNodalPerformanceManifest\.size\(\); \+\+i\)"
)


def _code(line: str, in_block_comment: bool) -> tuple[str, bool]:
    """Remove comments and quoted literals sufficiently for brace accounting."""
    out: list[str] = []
    i = 0
    quote = ""
    while i < len(line):
        if in_block_comment:
            end = line.find("*/", i)
            if end < 0:
                return "".join(out), True
            i, in_block_comment = end + 2, False
            continue
        if quote:
            if line[i] == "\\":
                i += 2
            elif line[i] == quote:
                quote = ""
                i += 1
            else:
                i += 1
            continue
        if line.startswith("//", i):
            break
        if line.startswith("/*", i):
            i, in_block_comment = i + 2, True
            continue
        if line[i] in "\"'":
            quote = line[i]
            i += 1
            continue
        out.append(line[i])
        i += 1
    return "".join(out), in_block_comment


def _process_body(lines: list[str]) -> tuple[int, list[tuple[int, int, str]]]:
    signature = "void process_outputs(pulp::audio::BufferView<float>& output"
    start = next(i for i, line in enumerate(lines) if signature in line)
    depth = 0
    in_comment = False
    opening = None
    loops: list[tuple[int, int, str]] = []
    for index in range(start, len(lines)):
        code, in_comment = _code(lines[index], in_comment)
        if opening is None:
            if "{" not in code:
                continue
            opening = depth + code.index("{")
        if UI_LOOP.search(code) or PERF_LOOP.search(code):
            loops.append((index + 1, depth, code.strip()))
        depth += code.count("{") - code.count("}")
        if opening is not None and depth == 0:
            break
    if opening is None:
        raise AssertionError("process(ProcessBuffers&) body not found")
    return start + 1, loops


def main() -> int:
    lines = SOURCE.read_text().splitlines()
    start, loops = _process_body(lines)
    marker = next(
        index for index, line in enumerate(lines)
        if "const auto patch_request = patch_request_.load" in line
    )
    end = next(index for index, line in enumerate(lines[marker:], marker)
               if "const auto ring_mod = read_parameter" in line)
    loops = [item for item in loops if marker < item[0] - 1 < end]
    ui = [item for item in loops if UI_LOOP.search(item[2])]
    perf = [item for item in loops if PERF_LOOP.search(item[2])]
    assert len(ui) == 1, f"expected one UI manifest scan in process(), got {ui}"
    assert len(perf) == 1, f"expected one performance manifest scan in process(), got {perf}"
    assert ui[0][1] == perf[0][1], (
        "outgoing manifest scans must be sibling loops; performance scan is nested in UI scan: "
        f"process starts at line {start}, UI={ui[0]}, performance={perf[0]}"
    )
    print(f"manifest scan scope: PASS (UI line {ui[0][0]}, performance line {perf[0][0]}, depth {ui[0][1]})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
