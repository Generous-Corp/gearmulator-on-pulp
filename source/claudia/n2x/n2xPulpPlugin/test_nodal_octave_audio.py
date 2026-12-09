#!/usr/bin/env python3
"""Bounded phase-tolerant frequency gate, original core versus installed CLAP.

Requires a private PULP_NODAL_ROM. No ROM data is written. Uses an isolated
process per capture and preserves raw captures and exact executable hashes.
This covers a controlled single-oscillator patch only, not general UI parity.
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


def frequency(samples):
    if len(samples) != RATE or not all(math.isfinite(x) for x in samples):
        raise ValueError("incomplete/nonfinite capture")
    mean = statistics.fmean(samples)
    centered = [x - mean for x in samples]
    rms = math.sqrt(statistics.fmean(x * x for x in centered))
    peak = max(abs(x) for x in centered)
    if rms < 1e-5:
        raise ValueError("silent capture")
    # Hysteresis rejects tiny recrossings; interpolated crossings avoid sample
    # quantization. Strict interval consistency rejects complex/multiple tones.
    armed = False
    crossings = []
    for i in range(1, len(centered)):
        if centered[i] < -0.2 * peak:
            armed = True
        if armed and centered[i - 1] <= 0 < centered[i]:
            crossings.append(i - 1 - centered[i - 1] /
                             (centered[i] - centered[i - 1]))
            armed = False
    periods = [b - a for a, b in zip(crossings, crossings[1:])]
    if len(periods) < 50:
        raise ValueError("insufficient periodic cycles")
    median = statistics.median(periods)
    scatter = statistics.pstdev(periods) / median
    if scatter > 0.02:
        raise ValueError(f"unstable period scatter={scatter}")
    return {"hz": RATE * (len(crossings) - 1) / (crossings[-1] - crossings[0]),
            "rms": rms, "period_scatter": scatter, "cycles": len(periods)}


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
               "not_covered": ["GUI", "LFO", "arpeggiator", "other presets",
                               "automation gestures", "realtime performance"], "runs": {}}
    try:
        for mode, executable in (("core", "core"), ("clap", str(args.clap.resolve()))):
            for label, octave, note in (("baseline", 2, 69), ("repeat", 2, 69),
                                         ("octave", 3, 69), ("note_reference", 2, 81)):
                key = mode + "_" + label
                raw = args.output / (key + ".f32")
                with (args.output / (key + ".log")).open("w") as log:
                    subprocess.run([str(args.probe.resolve()), executable, str(octave),
                                    str(raw.resolve()), str(note)], stdout=log,
                                   stderr=subprocess.STDOUT, timeout=60, check=True)
                values = array.array("f")
                values.frombytes(raw.read_bytes())
                receipt["runs"][key] = frequency(values)
        failures = []
        for mode in ("core", "clap"):
            baseline = receipt["runs"][mode + "_baseline"]["hz"]
            for label, ratio in (("repeat", 1), ("octave", 2), ("note_reference", 2)):
                measured = receipt["runs"][mode + "_" + label]["hz"] / baseline
                if abs(measured / ratio - 1) > 0.01:
                    failures.append(f"{mode} {label} ratio {measured}, expected {ratio}")
        for label in ("baseline", "repeat", "octave", "note_reference"):
            ratio = receipt["runs"]["clap_" + label]["hz"] / receipt["runs"]["core_" + label]["hz"]
            if abs(ratio - 1) > 0.01:
                failures.append(f"original/port frequency mismatch {label}: {ratio}")
        receipt.update(status="FAIL" if failures else "PASS", failures=failures)
    except (ValueError, OSError, subprocess.SubprocessError) as error:
        receipt.update(status="INCONCLUSIVE", error=str(error))
    (args.output / "receipt.json").write_text(json.dumps(receipt, indent=2) + "\n")
    print(json.dumps(receipt, indent=2))
    return 0 if receipt["status"] == "PASS" else 1


if __name__ == "__main__":
    raise SystemExit(main())
