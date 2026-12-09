#!/usr/bin/env python3
"""Exercise native Nodal pointer routes through the Cocoa CLAP GUI probe.

Run on a macOS GUI host after building native_nodal_gui_probe and the CLAP
bundle. This deliberately checks serialized processor state, not pixels alone.
"""

from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import struct
import subprocess


ROOT = Path(__file__).resolve().parent
MANIFEST = ROOT / "nodal_ui_manifest.json"


def saved_values(path: Path) -> dict[int, float]:
    data = path.read_bytes()
    if len(data) < 12 or data[:4] not in (b"PLST", b"PULP"):
        raise AssertionError(f"invalid Pulp state: {path}")
    # Pulp's current CLAP state envelope starts its parameter table at byte
    # 12. Keep decoding the older PLST fixture envelope used by legacy probes
    # so a sweep can compare installed builds across the format transition.
    header_size = 12 if data[:4] == b"PULP" else 28
    count_offset = 8 if data[:4] == b"PULP" else 24
    count = struct.unpack_from("<I", data, count_offset)[0]
    if count < 141 or len(data) < header_size + count * 8:
        raise AssertionError(f"incomplete Pulp parameters: {path}")
    values: dict[int, float] = {}
    for offset in range(header_size, header_size + count * 8, 8):
        param_id, value = struct.unpack_from("<If", data, offset)
        values[param_id] = value
    return values


def run_case(probe: Path, clap: Path, output: Path, name: str,
             *, clicks: str = "", drags: str = "",
             post_clicks: str = "") -> dict[int, float]:
    state = output / f"{name}.state"
    capture = output / f"{name}.png"
    log = output / f"{name}.log"
    env = os.environ.copy()
    env["PULP_GUI_PROBE_STATE_PATH"] = str(state)
    if clicks:
        env["PULP_GUI_PROBE_CLICKS"] = clicks
    if drags:
        env["PULP_GUI_PROBE_KNOB_DRAGS"] = drags
    if post_clicks:
        env["PULP_GUI_PROBE_POST_CLICKS"] = post_clicks
    with log.open("wb") as stream:
        result = subprocess.run([str(probe), str(clap), str(capture)],
                                env=env, stdout=stream, stderr=subprocess.STDOUT,
                                timeout=120, check=False)
    if result.returncode != 0:
        raise AssertionError(f"{name} GUI probe failed; inspect {log}")
    return saved_values(state)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("probe", type=Path)
    parser.add_argument("clap", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    controls = json.loads(MANIFEST.read_text())["controls"]
    ids = {item["id"]: 100 + index for index, item in enumerate(controls)}
    performance_controls = json.loads(
        MANIFEST.with_name("nodal_performance_manifest.json").read_text())["controls"]
    detune_id = 100 + len(controls) + next(
        index for index, item in enumerate(performance_controls)
        if item["id"] == "perf_unison_detune")
    master_id = 100 + len(controls) + 71 + 1

    # Source-design coordinates at 2275x1197, scaled by the probe to 960x506.
    base = run_case(args.probe, args.clap, args.output, "vm_off_osc2",
                    drags="1037,223,73")
    mapped = run_case(args.probe, args.clap, args.output, "vm_on_osc2",
                      clicks="76,1106", drags="1037,223,73")
    gain = run_case(args.probe, args.clap, args.output, "amplifier_gain",
                    drags="2103,204,354")
    detune = run_case(args.probe, args.clap, args.output, "unison_detune",
                      drags="948,1016,836")
    # The original VmMap only swaps controls with a paired Sens parameter.
    # PerfUnisonDetune has no such pair and stays independently adjustable.
    vm_mapped_detune = run_case(args.probe, args.clap, args.output,
                                "vm_on_unison_detune", clicks="76,1106",
                                drags="948,1016,836")
    octave = run_case(args.probe, args.clap, args.output, "octave_round",
                      drags="1037,223,73", post_clicks="1037,122")
    octave_exact = run_case(args.probe, args.clap, args.output, "octave_exact",
                            post_clicks="1037,122")
    # Regression order reported in REAPER: engage the OCT LED first, then drag
    # the adjacent semitone knob. The LED click must not capture the subsequent
    # knob gesture or leave the pitch route stuck.
    octave_then_pitch = run_case(
        args.probe, args.clap, args.output, "octave_then_pitch",
        clicks="1037,122", drags="1037,223,73")

    # These are the ordinary LED-backed buttons whose artwork can look
    # clickable even if the native overlay fails to route a host parameter.
    # Check both edges through the Cocoa editor and serialized state.
    toggle_points = {
        "unison": "892,916",
        "osc2_keytrack": "1177,493",
        "sync": "983,697",
        "filter_velocity": "1722,643",
        "distortion": "2049,800",
    }
    toggle_base = run_case(args.probe, args.clap, args.output, "toggles_base")
    for key, point in toggle_points.items():
        off_or_on = run_case(args.probe, args.clap, args.output,
                             f"toggle_{key}_once", clicks=point)
        restored = run_case(args.probe, args.clap, args.output,
                            f"toggle_{key}_twice", clicks=f"{point};{point}")
        param_id = ids[key]
        assert off_or_on[param_id] == 1.0 - toggle_base[param_id], (
            key, toggle_base[param_id], off_or_on[param_id])
        assert restored[param_id] == toggle_base[param_id], (
            key, toggle_base[param_id], restored[param_id])

    pitch_id = ids["osc2_pitch"]
    sensitivity_id = ids["o2_pitch_sens"]
    gain_id = ids["output"]  # legacy manifest name for CCGain
    assert base[pitch_id] > 72 and base[sensitivity_id] == 0, base
    assert mapped[pitch_id] == 72 and mapped[sensitivity_id] > 0, mapped
    assert gain[gain_id] < 127 and gain[master_id] == 255, gain
    assert detune[detune_id] == 8, detune
    assert vm_mapped_detune[detune_id] == detune[detune_id], vm_mapped_detune
    assert octave[pitch_id] == 120 and octave[sensitivity_id] == 0, octave
    assert octave_exact[pitch_id] == 72, octave_exact
    assert octave_then_pitch[pitch_id] > 72 and octave_then_pitch[sensitivity_id] == 0, octave_then_pitch
    print("native Nodal GUI routes: PASS "
          f"(VM off pitch={base[pitch_id]:.3f} sens={base[sensitivity_id]:.0f}; "
          f"VM on pitch={mapped[pitch_id]:.0f} sens={mapped[sensitivity_id]:.0f}; "
          f"Gain={gain[gain_id]:.0f} Master={gain[master_id]:.0f}; "
          f"Detune={detune[detune_id]:.0f} with VM map={vm_mapped_detune[detune_id]:.0f}; "
          f"OCT rounded={octave[pitch_id]:.0f} exact={octave_exact[pitch_id]:.0f}; "
          f"{len(toggle_points)} toggles on/off)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
