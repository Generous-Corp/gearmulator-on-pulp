#!/usr/bin/env python3
"""Fail closed if a native importer target still links or includes JUCE."""
from __future__ import annotations

import argparse
import pathlib
import re
import subprocess
import sys


def juce_symbols_in(binary: pathlib.Path):
    """Demangled symbols of the binary that live in namespace juce, or None if nm failed."""
    try:
        names = subprocess.run(["nm", "-j", str(binary)], check=True, text=True, capture_output=True).stdout
        demangled = subprocess.run(["c++filt"], input=names, check=True, text=True, capture_output=True).stdout
    except (OSError, subprocess.CalledProcessError):
        return None
    return [line for line in demangled.splitlines() if re.search(r"(?:^|[^A-Za-z0-9_])juce::", line)]


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("binary", type=pathlib.Path)
    parser.add_argument("--source", type=pathlib.Path,
                        default=pathlib.Path(__file__).with_name("native_nodal_processor.cpp"))
    parser.add_argument("--compile-commands", type=pathlib.Path)
    parser.add_argument("--extra-source", type=pathlib.Path, nargs="*", default=[],
                        help="further sources compiled into the binary that must not reference JUCE")
    parser.add_argument("--symbols", action="store_true",
                        help="also fail on any juce:: symbol in the binary (statically linked JUCE leaves them)")
    args = parser.parse_args()

    if not args.binary.is_file():
        print(f"JUCE-free target: FAIL: missing binary {args.binary}", file=sys.stderr)
        return 1
    if not args.source.is_file():
        print(f"JUCE-free target: FAIL: missing source {args.source}", file=sys.stderr)
        return 1

    try:
        linked = subprocess.run(["otool", "-L", str(args.binary)], check=True,
                                text=True, capture_output=True).stdout
    except (OSError, subprocess.CalledProcessError) as exc:
        print(f"JUCE-free target: FAIL: otool inspection failed: {exc}", file=sys.stderr)
        return 1
    linked_juce = [line.strip() for line in linked.splitlines()[1:]
                   if re.search(r"(?:/|\\)juce(?:/|\\)|Juce", line, re.IGNORECASE)]
    if linked_juce:
        print("JUCE-free target: FAIL: JUCE-linked libraries:", file=sys.stderr)
        print("\n".join(linked_juce), file=sys.stderr)
        return 1

    # Source-side guard catches accidental frontend/DSP leakage even when it
    # would be statically linked and therefore absent from otool output.
    for source_path in [args.source, *args.extra_source]:
        if not source_path.is_file():
            print(f"JUCE-free target: FAIL: missing source {source_path}", file=sys.stderr)
            return 1
        source = source_path.read_text()
        source_code = "\n".join(line.split("//", 1)[0] for line in source.splitlines())
        source_juce = [line.strip() for line in source_code.splitlines()
                       if re.search(r"(?:JuceHeader\.h|juce::|JUCE_MODULE_AVAILABLE|#\s*include\s*[<\"]juce_)", line)]
        if source_juce:
            print(f"JUCE-free target: FAIL: JUCE source references in {source_path}:", file=sys.stderr)
            print("\n".join(source_juce), file=sys.stderr)
            return 1

    if args.symbols:
        juce_symbols = juce_symbols_in(args.binary)
        if juce_symbols is None:
            print("JUCE-free target: FAIL: nm/c++filt inspection failed", file=sys.stderr)
            return 1
        if juce_symbols:
            print(f"JUCE-free target: FAIL: {len(juce_symbols)} juce:: symbols, e.g.:", file=sys.stderr)
            print("\n".join(juce_symbols[:10]), file=sys.stderr)
            return 1

    if args.compile_commands:
        if not args.compile_commands.is_file():
            print(f"JUCE-free target: FAIL: missing compile database {args.compile_commands}", file=sys.stderr)
            return 1
        compile_text = args.compile_commands.read_text()
        # the original framework's modules (3rdparty/framework, framework/modules, juce_core & co) or a JuceHeader. Gearmulator's own
        # source/framework/juce/ folder is not the original framework: its patch database compiles without the framework.
        if re.search(r"3rdparty[/\\]JUCE|JUCE[/\\]modules|[/\\]juce_[a-z_]+[/\\]|JuceHeader", compile_text):
            print("JUCE-free target: FAIL: JUCE include path in compile database", file=sys.stderr)
            return 1

    print(f"JUCE-free target: PASS (no JUCE link, source{' or symbol' if args.symbols else ''} dependency: {args.binary})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
