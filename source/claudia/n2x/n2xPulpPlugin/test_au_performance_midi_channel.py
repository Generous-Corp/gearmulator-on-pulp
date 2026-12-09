#!/usr/bin/env python3
"""Performance recall keeps out-of-range Slot MIDI channel bytes.

The original keeps a performance's Slot C/D MIDI channel bytes of 0xFF on the
emulator (its parameters show them clamped to "Off" without writing back).
This takes the AU's own multi dump, sets Slot C and D MIDI channel to 0xFF,
recalls it through MusicDeviceSysEx, and requires the emulator's full multi
payload to equal the sent one; then reloads the saved session in a fresh
instance and requires the same. Exits 77 without PULP_NODAL_ROM.

Usage: test_au_performance_midi_channel.py <sysex-state probe> <AU executable> <out dir>
"""
import os
import plistlib
import subprocess
import sys
from pathlib import Path

MULTI_SIZE = 715
HEADER = 6
# n2x MultiParam SlotAMidiChannel (264) is the first multi parameter, packed
# as two nibbles after the four 132-byte singles.
SLOT_MIDI_CHANNEL = HEADER + 4 * 132
AU = ['NativeNodalRmlProofAUFactory', 'aumu', 'Nnrl', 'PImp']


def blobs(value):
    if isinstance(value, (bytes, bytearray)):
        yield bytes(value)
    elif isinstance(value, dict):
        for item in value.values():
            yield from blobs(item)
    elif isinstance(value, list):
        for item in value:
            yield from blobs(item)


def multi_dumps(plist_path):
    """Every complete n2x multi dump (F0 33 <dev> 04 ... F7) in a saved state."""
    found = []
    for blob in blobs(plistlib.loads(plist_path.read_bytes())):
        start = 0
        while (start := blob.find(b'\xf0\x33', start)) >= 0:
            end = start + MULTI_SIZE
            if end <= len(blob) and blob[start + 3] == 0x04 and blob[end - 1] == 0xf7 and \
                    all(b < 0x80 for b in blob[start + 1:end - 1]):
                found.append(blob[start:end])
            start += 1
    return found


def main():
    if len(sys.argv) != 4:
        print(__doc__)
        return 64
    if not os.environ.get('PULP_NODAL_ROM'):
        print('PERFORMANCE_MIDI_CHANNEL SKIP reason=PULP_NODAL_ROM_unset')
        return 77
    probe, au, out = sys.argv[1], sys.argv[2], Path(sys.argv[3])
    out.mkdir(parents=True, exist_ok=True)

    def state(name, *extra):
        path = out / name
        subprocess.run([probe, au, *AU, str(path), *extra], check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        dumps = multi_dumps(path)
        if len(dumps) != 1:
            raise SystemExit(f'{name}: expected one multi dump, found {len(dumps)}')
        return dumps[0]

    performance = bytearray(state('initial.plist'))
    for offset in range(SLOT_MIDI_CHANNEL + 4, SLOT_MIDI_CHANNEL + 8):  # Slot C, Slot D
        performance[offset] = 0x0f
    sent = out / 'performance-slot-cd-midi-ff.syx'
    sent.write_bytes(performance)
    failures = 0
    for name, extra in (('recalled.plist', ['--sysex', str(sent)]),
                        ('reloaded.plist', ['--load', str(out / 'recalled.plist')])):
        dump = state(name, *extra)
        diffs = [i for i in range(HEADER, MULTI_SIZE - 1) if dump[i] != performance[i]]
        ok = not diffs
        failures += not ok
        print(f'PERFORMANCE_MIDI_CHANNEL {"PASS" if ok else "FAIL"} {name.split(".")[0]} '
              f'payload_diffs={diffs} slot_c_d={dump[SLOT_MIDI_CHANNEL + 4:SLOT_MIDI_CHANNEL + 8].hex()}')
    return 1 if failures else 0


if __name__ == '__main__':
    raise SystemExit(main())
