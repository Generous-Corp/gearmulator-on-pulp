#!/usr/bin/env python3
"""Channel-voice MIDI sent to the AU reaches the emulator.

Runs native_nodal_au_midi_input_probe once per scenario (each a fresh AU
instance) and compares what the emulator played with the same held note and
no message: a full pitch bend raises the pitch by at least 1.5 semitones (the
default patch bends 3), sustain (CC64) keeps the note sounding after
note-off, channel pressure routed to filter cutoff opens the filter, and the
mod wheel (routed to the filter by the default patch) brightens the note.
Bank select + program change are covered by the AU program-change routing
receipt (native_nodal_au_browser_probe --program-change). Exits 77 without
PULP_NODAL_ROM.

Usage: test_au_midi_input.py <probe> <AU executable>
"""
import os
import re
import subprocess
import sys


def run(probe, au, scenario):
    out = subprocess.run([probe, au, 'NativeNodalRmlProofAUFactory', 'Nnrl', scenario],
                         capture_output=True, text=True, timeout=120)
    match = re.search(r'AU_MIDI_INPUT (.*)', out.stdout)
    if out.returncode or not match:
        raise SystemExit(f'{scenario}: probe failed rc={out.returncode}\n{out.stderr[-2000:]}')
    print(match.group(0))
    return {k: (float(v) if k != 'scenario' else v)
            for k, v in (pair.split('=') for pair in match.group(1).split())}


def main():
    if len(sys.argv) != 3:
        print(__doc__)
        return 64
    if not os.environ.get('PULP_NODAL_ROM'):
        print('AU_MIDI_INPUT SKIP reason=PULP_NODAL_ROM_unset')
        return 77
    probe, au = sys.argv[1:]
    m = {s: run(probe, au, s)
         for s in ('base', 'pitch_bend', 'mod_wheel', 'sustain', 'pressure_base', 'pressure')}
    base = m['base']
    checks = {
        # +1.5 semitones is x1.091.
        'pitch_bend': m['pitch_bend']['f0_hz'] >= base['f0_hz'] * 2 ** (1.5 / 12),
        'sustain': m['sustain']['tail_rms'] > max(10 * base['tail_rms'], 0.01),
        'pressure': m['pressure']['brightness'] > 1.5 * m['pressure_base']['brightness'] or
                    m['pressure']['held_rms'] > 1.5 * m['pressure_base']['held_rms'],
        # The default patch routes the mod wheel to the filter: it brightens.
        'mod_wheel': m['mod_wheel']['brightness'] > 1.5 * base['brightness'] or
                     m['mod_wheel']['f0_spread_hz'] > base['f0_spread_hz'] + 0.5,
    }
    for name, ok in checks.items():
        print(f'AU_MIDI_INPUT_CHECK {name} {"PASS" if ok else "FAIL"}')
    return 0 if all(checks.values()) else 1


if __name__ == '__main__':
    raise SystemExit(main())
