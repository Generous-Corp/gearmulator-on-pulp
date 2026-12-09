#!/usr/bin/env python3
"""Verify that every generated RmlUi asset manifest entry is in a bundle.

The source manifest generator validates the operator-supplied inputs. This
post-build check validates the other half of the closure contract: every
manifest entry must be present in the installed bundle with the same bytes.
"""

from __future__ import annotations

import argparse
import hashlib
import re
import sys
from pathlib import Path


ENTRY = re.compile(r'\{"([^"\\]+)", "([0-9a-f]{64})"\},')
# decorator: image(name.ext ...) in a stylesheet. Names without an extension
# are RmlUi sprite-sheet entries, not files.
IMAGE_REFERENCE = re.compile(r'image\(\s*["\']?([^\s"\')]+\.(?:png|jpg|jpeg))')


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--root", type=Path, required=True,
                        help="bundle Resources/rml directory")
    parser.add_argument("--manifest", type=Path, required=True,
                        help="generated C++ asset manifest")
    args = parser.parse_args()

    text = args.manifest.read_text(encoding="utf-8")
    entries = ENTRY.findall(text)
    if not entries:
        print("asset closure: manifest has no entries", file=sys.stderr)
        return 1
    failures: list[str] = []
    for relative, expected in entries:
        path = args.root / relative
        if not path.is_file():
            failures.append(f"missing {relative}")
            continue
        actual = hashlib.sha256(path.read_bytes()).hexdigest()
        if actual != expected:
            failures.append(f"hash mismatch {relative}: {actual} != {expected}")
    for stylesheet in sorted(args.root.glob("*.rcss")):
        for name in sorted(set(IMAGE_REFERENCE.findall(
                stylesheet.read_text(encoding="utf-8", errors="replace")))):
            if not (args.root / name).is_file():
                failures.append(f"{stylesheet.name} references missing image {name}")
    if failures:
        for failure in failures:
            print(f"asset closure: {failure}", file=sys.stderr)
        return 1
    print(f"asset closure: PASS ({len(entries)} manifest entries)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
