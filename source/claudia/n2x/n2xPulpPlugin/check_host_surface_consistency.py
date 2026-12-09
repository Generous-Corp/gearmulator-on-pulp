#!/usr/bin/env python3
"""Cross-check the host surface against the editor's view of the emulator.

Each dump-<part>.json is taken with that part selected, after the editor has
rehydrated its controls from the emulator. For every editor control that maps
to a host parameter of that part, the host value must equal the editor value
(clamped to the host range). Reads id-mapping.json (the host-surface probe's
routing dump, with ranges) and consistency-<part>.json from the directory. Prints one line per mismatch; exits 1 on any.
"""
import json
import sys
from pathlib import Path

here = Path(sys.argv[1])
mapping = json.loads((here / 'id-mapping.json').read_text())
ranges = {row['name']: row for row in mapping['routes']}
compared = mismatches = 0
for part, letter in enumerate('ABCD'):
    dump = json.loads((here / f'consistency-{letter}.json').read_text())
    for entry in mapping['editor']:
        parts = entry['parts']
        host = parts[part] if len(parts) == 4 else parts[0]
        if not host:
            continue
        editor = dump['editor'][str(entry['editor_id'])]
        value = dump['host'][host['name']]
        if entry['editor_name'] in ('perf_output_mode_ab', 'perf_output_mode_cd'):
            continue  # packed into PerfOutModeABCD; checked below
        meta = ranges[host['name']]
        expected = min(max(round(editor), meta['min']), meta['max'])
        compared += 1
        if value != expected:
            mismatches += 1
            print(f'MISMATCH part={letter} editor={entry["editor_name"]}={editor} host={host["name"]!r}={value}')
    ab = dump['editor'][str(next(e['editor_id'] for e in mapping['editor'] if e['editor_name'] == 'perf_output_mode_ab'))]
    cd = dump['editor'][str(next(e['editor_id'] for e in mapping['editor'] if e['editor_name'] == 'perf_output_mode_cd'))]
    compared += 1
    if dump['host'][' PerfOutModeABCD'] != (int(ab) & 15) | ((int(cd) & 15) << 4):
        mismatches += 1
        print(f'MISMATCH part={letter} PerfOutModeABCD={dump["host"][" PerfOutModeABCD"]} ab={ab} cd={cd}')
print(f'CONSISTENCY compared={compared} mismatches={mismatches}')
sys.exit(1 if mismatches else 0)
