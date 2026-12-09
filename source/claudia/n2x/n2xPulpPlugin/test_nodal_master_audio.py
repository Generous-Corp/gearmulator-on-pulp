#!/usr/bin/env python3
"""Original-core/CLAP MasterVolume 255,255,0,255 gate; phase-independent RMS.

Uses private PULP_NODAL_ROM, records no ROM. The probe sustains one controlled
oscillator while changing master hardware gain. This tests host parameter to
SysEx to audio only; actual RmlUi input binding has a separate DOM test.
"""
import argparse
import array
import hashlib
import json
import math
from pathlib import Path
import statistics
import subprocess

RATE = 98304
LABELS = ("baseline", "repeat", "mute", "restore")


def sha(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("probe", type=Path)
    parser.add_argument("clap", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    receipt = {"status": "INCOMPLETE", "probe_sha256": sha(args.probe),
               "clap_sha256": sha(args.clap), "sample_rate": RATE,
               "scope": "controlled oscillator original core versus CLAP host parameter",
               "not_covered": ["GUI", "other presets", "realtime performance"],
               "runs": {}}
    try:
        for mode, executable in (("core", "core"), ("clap", str(args.clap.resolve()))):
            raw = args.output / (mode + ".f32")
            with (args.output / (mode + ".log")).open("w") as log:
                subprocess.run([str(args.probe.resolve()), executable, str(raw.resolve())],
                               stdout=log, stderr=subprocess.STDOUT, timeout=90, check=True)
            values = array.array("f")
            values.frombytes(raw.read_bytes())
            if len(values) != RATE * 4 or not all(math.isfinite(x) for x in values):
                raise ValueError("incomplete/nonfinite " + mode)
            receipt["runs"][mode] = {"capture_sha256": sha(raw)}
            for i, label in enumerate(LABELS):
                window = values[i * RATE:(i + 1) * RATE]
                receipt["runs"][mode][label] = {
                    "rms": math.sqrt(statistics.fmean(x*x for x in window)),
                    "peak": max(abs(x) for x in window)}
        failures = []
        for mode in ("core", "clap"):
            run = receipt["runs"][mode]
            baseline = run["baseline"]["rms"]
            if baseline < 1e-5:
                failures.append(mode + " silent baseline")
                continue
            for label in ("repeat", "restore"):
                ratio = run[label]["rms"] / baseline
                if abs(ratio - 1) > 0.03:
                    failures.append(f"{mode} {label} RMS ratio {ratio} outside3percent")
            if run["mute"]["peak"] > max(1e-7, baseline * 1e-4):
                failures.append(mode + " non-silent mute")
        for label in ("baseline", "repeat", "restore"):
            original = receipt["runs"]["core"][label]["rms"]
            port = receipt["runs"]["clap"][label]["rms"]
            if original <= 1e-5 or abs(port / original - 1) > 0.03:
                failures.append(label + " original/port RMS mismatch")
        receipt.update(status="FAIL" if failures else "PASS", failures=failures)
    except (ValueError, OSError, subprocess.SubprocessError) as error:
        receipt.update(status="INCONCLUSIVE", error=str(error))
    (args.output / "receipt.json").write_text(json.dumps(receipt, indent=2) + "\n")
    print(json.dumps(receipt, indent=2))
    return 0 if receipt["status"] == "PASS" else 1


if __name__ == "__main__":
    raise SystemExit(main())
