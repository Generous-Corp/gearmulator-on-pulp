#!/usr/bin/env python3
"""A CMake reconfigure must not modify a built, signed AU bundle.

Configure-time steps that write into a bundle (for example rewriting a
bundled dylib's install names) change signed bytes and leave the component
invalid until its target rebuilds; loading it then fails with SIGKILL. This
check hashes every file in the built bundle, verifies its signature, reruns
the CMake configure step for the same build tree, and requires the bundle to
be byte-identical and still validly signed.

Exit codes: 0 pass, 1 fail, 77 skip (bundle not built yet).
"""

import argparse
import hashlib
import pathlib
import subprocess
import sys


def snapshot(bundle: pathlib.Path) -> dict[str, str]:
    digests = {}
    for path in sorted(bundle.rglob("*")):
        if path.is_file() and not path.is_symlink():
            digests[str(path.relative_to(bundle))] = hashlib.sha256(
                path.read_bytes()).hexdigest()
    return digests


def verify(bundle: pathlib.Path) -> tuple[bool, str]:
    result = subprocess.run(
        ["codesign", "--verify", "--deep", "--strict", str(bundle)],
        capture_output=True, text=True)
    return result.returncode == 0, (result.stdout + result.stderr).strip()


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--source", required=True)
    parser.add_argument("--build", required=True)
    parser.add_argument("--bundle", required=True)
    args = parser.parse_args()
    bundle = pathlib.Path(args.bundle)
    if not bundle.is_dir():
        print(f"SKIP AU bundle not built: {bundle}")
        return 77

    ok, detail = verify(bundle)
    if not ok:
        print(f"FAIL bundle signature invalid before reconfigure: {detail}")
        return 1
    before = snapshot(bundle)
    if not before:
        print("FAIL bundle contains no files; nothing was measured")
        return 1

    configure = subprocess.run(
        ["cmake", "-S", args.source, "-B", args.build],
        capture_output=True, text=True)
    if configure.returncode != 0:
        print("FAIL reconfigure failed:\n" + configure.stdout + configure.stderr)
        return 1

    after = snapshot(bundle)
    changed = sorted(name for name in before.keys() | after.keys()
                     if before.get(name) != after.get(name))
    ok, detail = verify(bundle)
    if changed:
        print("FAIL reconfigure modified the built AU bundle: " + ", ".join(changed))
    if not ok:
        print(f"FAIL bundle signature invalid after reconfigure: {detail}")
    if changed or not ok:
        return 1
    print(f"NODAL_AU_RECONFIGURE_SIGNATURE_PASS files={len(before)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
