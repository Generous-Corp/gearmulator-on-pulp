#!/usr/bin/env python3
"""Diff two AU parameter-surface dumps from native_nodal_au_param_surface_probe.

Compares, per AU parameter ID: presence and list order, name, unit, range,
default, flags, clump (and clump name), value strings, and value -> text at
every sampled value. Text -> value is compared as a round trip: each side must
parse its own text to a value that renders as the same text (rows say where
it does not). Writes a JSON report and a Markdown summary; exits non-zero
when any difference is not covered by --allow.
"""
import argparse
import json
from pathlib import Path


def load(path):
    data = json.loads(Path(path).read_text())
    return data, {p['id']: p for p in data['parameters']}


def round_trip_failures(param):
    """Sampled texts that do not survive text -> value -> text."""
    return [row[:3] for row in param['text'] if row[1] is None or row[3] is None or row[3] != row[1]]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('original')
    parser.add_argument('ours')
    parser.add_argument('--json-out', type=Path, required=True)
    parser.add_argument('--md-out', type=Path, required=True)
    parser.add_argument('--allow', action='append', default=[],
                        help='difference kind that is an explained exception')
    args = parser.parse_args()
    orig_doc, orig = load(args.original)
    ours_doc, ours = load(args.ours)
    rows = []

    def add(kind, pid, detail):
        rows.append({'kind': kind, 'id': pid,
                     'name': (orig.get(pid) or ours.get(pid) or {}).get('name'), 'detail': detail})

    for pid in orig:
        if pid not in ours:
            add('missing', pid, 'present in original only')
    for pid in ours:
        if pid not in orig:
            add('extra', pid, 'present in ours only')
    if [p['id'] for p in orig_doc['parameters']] != [p['id'] for p in ours_doc['parameters']]:
        add('order', None, 'parameter list order differs')
    if orig_doc.get('clumps') != ours_doc.get('clumps'):
        add('clump_names', None, {'original': orig_doc.get('clumps'), 'ours': ours_doc.get('clumps')})
    text_checked = 0
    for pid, o in orig.items():
        u = ours.get(pid)
        if not u:
            continue
        for field in ('name', 'unit', 'unit_name', 'min', 'max', 'default', 'flags', 'clump'):
            if o[field] != u[field] and not (isinstance(o[field], float) and abs(o[field] - u[field]) < 1e-6):
                add(field, pid, {'original': o[field], 'ours': u[field]})
        if o.get('value_strings') != u.get('value_strings'):
            add('value_strings', pid, {'original': o.get('value_strings'), 'ours': u.get('value_strings')})
        if o['grid'] != u['grid'] or len(o['text']) != len(u['text']):
            add('text_grid', pid, {'original': o['grid'], 'ours': u['grid']})
            continue
        diffs = [(a[0], a[1], b[1]) for a, b in zip(o['text'], u['text']) if a[1] != b[1]]
        text_checked += len(o['text'])
        if diffs:
            add('value_to_text', pid, diffs[:5] + ([f'... {len(diffs)} total'] if len(diffs) > 5 else []))
        ours_bad = round_trip_failures(u)
        if ours_bad:
            add('ours_text_to_value', pid, ours_bad[:5])
        orig_bad = round_trip_failures(o)
        if orig_bad:
            add('original_text_to_value', pid, orig_bad[:3] + [f'{len(orig_bad)} of {len(o["text"])} samples'])

    kinds = {}
    for row in rows:
        kinds[row['kind']] = kinds.get(row['kind'], 0) + 1
    unexplained = {k: v for k, v in kinds.items() if k not in args.allow}
    report = {'original': args.original, 'ours': args.ours,
              'original_count': len(orig), 'ours_count': len(ours),
              'value_to_text_samples_compared': text_checked,
              'difference_counts': kinds, 'allowed': args.allow,
              'unexplained': unexplained, 'rows': rows}
    args.json_out.write_text(json.dumps(report, indent=1) + '\n')
    lines = [f'# AU parameter surface diff', '',
             f'- original: `{args.original}` ({len(orig)} parameters)',
             f'- ours: `{args.ours}` ({len(ours)} parameters)',
             f'- value->text samples compared: {text_checked}',
             f'- difference rows by kind: {kinds or "none"}',
             f'- allowed (explained) kinds: {args.allow or "none"}',
             f'- unexplained: {unexplained or "none"}', '']
    if rows:
        lines += ['| kind | id | name | detail |', '|---|---|---|---|']
        for row in rows[:400]:
            detail = json.dumps(row['detail'])
            lines.append(f"| {row['kind']} | {row['id']} | {row['name']!r} | {detail[:200]} |")
    args.md_out.write_text('\n'.join(lines) + '\n')
    print(json.dumps({'counts': kinds, 'unexplained': unexplained}))
    return 1 if unexplained else 0


if __name__ == '__main__':
    raise SystemExit(main())
