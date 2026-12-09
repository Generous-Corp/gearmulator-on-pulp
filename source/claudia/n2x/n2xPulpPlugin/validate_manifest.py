#!/usr/bin/env python3
"""Fail-closed cross-check of the manifest against public Nodal CC symbols."""
from __future__ import annotations
import argparse
import json
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parent
SYMBOLS = {
    "portamento":"CCPortamento", "lfo1_rate":"CCLfo1Rate", "lfo1_waveform":"CCLfo1Waveform",
    "lfo1_dest":"CCLfo1Dest", "lfo1_level":"CCLfo1Level", "lfo2_rate":"CCLfo2Rate",
    "lfo2_dest":"CCLfo2Dest", "arp_range":"CCArpRange", "mod_env_attack":"CCModEnvA",
    "mod_env_decay":"CCModEnvD", "mod_env_dest":"CCModEnvDest", "mod_env_level":"CCModEnvLevel",
    "osc1_waveform":"CCO1Waveform", "osc2_waveform":"CCO2Waveform", "osc2_pitch":"CCO2Pitch",
    "osc2_pitch_fine":"CCO2PitchFine", "fm_depth":"CCFmDepth", "osc2_keytrack":"CCO2Keytrack",
    "pulse_width":"CCPW", "sync":"CCSync", "mix":"CCMix", "amp_env_attack":"CCAmpEnvA",
    "amp_env_decay":"CCAmpEnvD", "amp_env_sustain":"CCAmpEnvS", "amp_env_release":"CCAmpEnvR",
    "filter_env_attack":"CCFilterEnvA", "filter_env_decay":"CCFilterEnvD", "filter_env_sustain":"CCFilterEnvS",
    "filter_env_release":"CCFilterEnvR", "filter_type":"CCFilterType", "cutoff":"CCCutoff",
    "resonance":"CCResonance", "filter_env_amount":"CCFilterEnvAmount", "filter_velocity":"CCFilterVelocity",
    "filter_keytrack":"CCFilterKeytrack", "distortion":"CCDistortion", "auto":"CCAuto",
    "mix_secondary":"CCMix", "output":"CCGain", "voice_mode":"CCVoiceMode",
    "modwheel_dest":"CCModWheelDest", "unison":"CCUnison", "octave_shift":"CCOctaveShift",
}

def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--gear-root", required=True, type=Path)
    ap.add_argument("--manifest", type=Path, default=ROOT / "nodal_ui_manifest.json")
    args = ap.parse_args()
    header = args.gear_root / "source/claudia/n2x/n2xLib/n2xmiditypes.h"
    text = header.read_text()
    symbols = {name: int(value) for name, value in re.findall(r"\b(CC\w+)\s*=\s*(\d+)", text)}
    data = json.loads(args.manifest.read_text())
    controls = data["controls"]
    if len(controls) != 68 or len({c["id"] for c in controls}) != 68:
        raise SystemExit("FAIL: manifest must contain 68 unique controls")
    findings = []
    by_cc = {}
    for control in controls:
        by_cc.setdefault(int(control["cc"]), []).append(control)
    for cc, entries in by_cc.items():
        if len(entries) > 1 and not all(e.get("single_param") is not None for e in entries) and not (len(entries) == 2 and entries[1].get("alias_of") == entries[0]["id"]):
            findings.append({"cc": cc, "reason": "unclassified duplicate CC", "ids": [e["id"] for e in entries]})
    for c in controls:
        if c.get("single_param") is not None:
            continue
        symbol = SYMBOLS.get(c["id"])
        if symbol is None or symbol not in symbols:
            findings.append({"id": c["id"], "reason": "missing source symbol", "symbol": symbol})
        elif int(c["cc"]) != symbols[symbol]:
            findings.append({"id": c["id"], "reason": "CC mismatch", "manifest": c["cc"], "source": symbols[symbol]})
    if findings:
        print(json.dumps({"status":"FAIL", "findings":findings}, indent=2))
        return 1
    print(json.dumps({"status":"PASS", "controls":len(controls), "source_header":str(header), "aliases":{"mix_secondary":"CCMix", "output":"CCGain"}}, indent=2))
    return 0

if __name__ == "__main__":
    raise SystemExit(main())
