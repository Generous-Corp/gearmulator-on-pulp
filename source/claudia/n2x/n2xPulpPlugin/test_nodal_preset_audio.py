#!/usr/bin/env python3
"""Source-core versus real Rml host-access preset actions, controlled patches only."""
import argparse
import array
import json
from pathlib import Path
import subprocess
from test_nodal_octave_audio import RATE, frequency, sha

LABELS = ("select_A", "repeat_A", "next_B", "previous_A", "select_B", "return_A", "same_slot_CC_perf_B", "same_slot_CC_perf_A")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("probe", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--warmup", action="store_true", help="process one second before first UI action")
    parser.add_argument("--preinit-octave", type=int, choices=(2,3))
    parser.add_argument("--reprepare", action="store_true")
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    receipt = {"status": "INCOMPLETE", "probe_sha256": sha(args.probe),
               "sample_rate": RATE, "warmup": args.warmup, "preinit_octave": args.preinit_octave, "reprepare": args.reprepare, "runs": {},
               "scope": "generated A/B patches; Rml host-access actions to real processor audio",
               "not_covered": ["GUI", "installed host", "factory banks", "realtime performance"]}
    failures = []
    try:
        fixtures = args.output / "fixtures"
        for mode in ("core", "product"):
            raw = args.output / (mode + ".f32")
            with (args.output / (mode + ".log")).open("w") as log:
                subprocess.run([str(args.probe.resolve()), mode, str(fixtures.resolve()), str(raw.resolve())] + (["--warmup"] if args.warmup else []) + (["--preinit-octave", str(args.preinit_octave)] if args.preinit_octave is not None else []) + (["--reprepare"] if args.reprepare else []),
                               stdout=log, stderr=subprocess.STDOUT, check=True, timeout=120)
            samples = array.array("f")
            samples.frombytes(raw.read_bytes())
            if len(samples) != RATE * len(LABELS):
                raise ValueError("incomplete capture " + mode)
            receipt["runs"][mode] = {}
            for i, label in enumerate(LABELS):
                try:
                    receipt["runs"][mode][label] = frequency(samples[i*RATE:(i+1)*RATE])
                except ValueError as error:
                    receipt["runs"][mode][label] = {"error": str(error)}
                    failures.append(f"{mode} {label}: {error}")
        receipt["fixtures"] = {p.name: sha(p) for p in fixtures.glob("*.syx")}
        for mode in ("core", "product"):
            baseline = receipt["runs"]["core"]["repeat_A"]["hz"]
            for label in LABELS:
                if "hz" not in receipt["runs"][mode][label]:
                    continue
                expected = 2 if label in ("next_B", "select_B", "same_slot_CC_perf_B") else 1
                if label=="select_A" and args.preinit_octave is not None:
                    expected = 2 ** (args.preinit_octave-2)
                ratio = receipt["runs"][mode][label]["hz"] / baseline
                if abs(ratio / expected - 1) > 0.01:
                    failures.append(f"{mode} {label} frequency ratio {ratio}, expected {expected}")
        for label in LABELS:
            if any("hz" not in receipt["runs"][mode][label] for mode in ("core", "product")):
                continue
            ratio = receipt["runs"]["product"][label]["hz"] / receipt["runs"]["core"][label]["hz"]
            if abs(ratio - 1) > 0.01:
                failures.append(f"{label} original/port frequency ratio {ratio}")
        receipt.update(status="FAIL" if failures else "PASS", failures=failures)
    except (ValueError, OSError, subprocess.SubprocessError) as error:
        receipt.update(status="INCONCLUSIVE", error=str(error))
    (args.output / "receipt.json").write_text(json.dumps(receipt, indent=2) + "\n")
    print(json.dumps(receipt, indent=2))
    return 0 if receipt["status"] == "PASS" else 1


if __name__ == "__main__":
    raise SystemExit(main())
