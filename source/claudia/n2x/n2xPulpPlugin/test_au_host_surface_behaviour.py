#!/usr/bin/env python3
"""ROM-backed host-surface behaviour checks for the built AU.

Drives native_nodal_au_host_surface_probe through the host-surface scenarios: host writes to selected and unselected
parts, editor writes mirroring back, multi parameters persisting through
save/reload, host/editor consistency for every part at start-up and after
edits, loading a session saved by a build without the host surface, and the
negative controls that must fail. Exits 77 without PULP_NODAL_ROM.

Usage: test_au_host_surface_behaviour.py <probe> <AU executable> <out dir>
           [--migration <plist saved by an older build>]
"""
import argparse
import os
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
FACTORY = ['NativeNodalRmlProofAUFactory', 'Nnrl']


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('probe')
    parser.add_argument('au')
    parser.add_argument('out', type=Path)
    parser.add_argument('--migration', type=Path)
    args = parser.parse_args()
    if not os.environ.get('PULP_NODAL_ROM'):
        print('HOST_SURFACE_BEHAVIOUR SKIP reason=PULP_NODAL_ROM_unset')
        return 77
    out = args.out
    out.mkdir(parents=True, exist_ok=True)
    failures = []

    def run(name, steps, expect_exit=0):
        log = out / f'{name}.log'
        with log.open('w') as handle:
            rc = subprocess.run([args.probe, args.au, *FACTORY, *steps], stdout=handle,
                                stderr=subprocess.STDOUT).returncode
        ok = rc == expect_exit
        print(f'HOST_SURFACE_BEHAVIOUR {"PASS" if ok else "FAIL"} {name} exit={rc} expected={expect_exit}')
        if not ok:
            failures.append(name)
        return ok

    run('routing', [f'routing:{out}/id-mapping.json'])
    saved = out / 'behaviour-saved.plist'
    run('behaviour', [
        'render:150', f'dump:{out}/behaviour-start.json',
        'sethost:B Cutoff:17', 'render:60', 'expecthost:B Cutoff:17', 'expecthost:A Cutoff:100', 'expect:130:100',
        'sethost:A Resonance:99', 'render:30', 'expect:131:99', 'expecthost:A Resonance:99',
        'sethost: PerfSelectedSlot:1', 'render:150', 'expect:239:1', 'expect:130:17', 'expecthost:B Cutoff:17',
        'set:130:55', 'render:30', 'expecthost:B Cutoff:55',
        'sethost:C RingMod:1', 'sethost:C Sync:1', 'sethost:C Cutoff:5', 'render:60',
        'sethost: PerfSelectedSlot:2', 'render:150', 'expect:241:1', 'expect:119:1', 'expect:130:5',
        'expecthost:B RingMod:0', 'expecthost:B Sync:0',
        'sethost: LFO 1 Sync A:6', 'render:30', 'expect:201:6',
        'sethost: PerfGlobalMidiChannel:5', 'sethost: PerfProgramSelectB:42', 'sethost: PerfOutModeABCD:33',
        'render:60', f'save:{saved}', f'dump:{out}/behaviour-end.json'])
    run('behaviour-reload', [
        'render:20', f'load:{saved}', 'render:200',
        'expecthost: PerfGlobalMidiChannel:5', 'expecthost: PerfProgramSelectB:42', 'expecthost: PerfOutModeABCD:33',
        'expecthost:B Cutoff:55', 'expecthost:C Cutoff:5', 'expecthost:C RingMod:1', 'expecthost:C Sync:1',
        'expecthost: LFO 1 Sync A:6', 'expecthost: PerfSelectedSlot:2', 'expecthost:A Resonance:99',
        f'dump:{out}/behaviour-reload.json'])

    # Consistency: with each part selected the editor rehydrates from the
    # emulator; every mapped host parameter of that part must agree with it.
    edits = ['sethost:B Cutoff:21', 'sethost:B Lfo1Waveform:3', 'sethost:C ModEnvLevelSens:-40',
             'sethost:D FilterType:4', 'sethost:D Distortion:1', 'sethost:D RingMod:1',
             'sethost:C O2Pitch:90', 'render:60']
    for phase, phase_edits in (('start', []), ('edited', edits)):
        steps = ['render:150', *phase_edits, f'dump:{out}/consistency-A.json']
        for part, letter in ((1, 'B'), (2, 'C'), (3, 'D')):
            steps += [f'sethost: PerfSelectedSlot:{part}', 'render:150', f'dump:{out}/consistency-{letter}.json']
        if run(f'consistency-{phase}-dumps', steps):
            with (out / f'consistency-{phase}.log').open('w') as handle:
                rc = subprocess.run([sys.executable, str(HERE / 'check_host_surface_consistency.py'), str(out)],
                                    stdout=handle, stderr=subprocess.STDOUT).returncode
            print(f'HOST_SURFACE_BEHAVIOUR {"PASS" if rc == 0 else "FAIL"} consistency-{phase} exit={rc}')
            if rc:
                failures.append(f'consistency-{phase}')
            for letter in 'ABCD':
                (out / f'consistency-{letter}.json').replace(out / f'consistency-{phase}-{letter}.json')

    # Negative control: without the B write, selecting B must not show 17.
    run('control-no-write', ['render:150', 'sethost: PerfSelectedSlot:1', 'render:150', 'expect:130:17'],
        expect_exit=1)

    if args.migration:
        # A session saved by a build without the host surface: the surface is
        # derived from the emulator blob, not from the (absent) chunk values.
        run('migration-load', [
            'render:20', f'load:{args.migration}', 'render:200',
            'expecthost:B Cutoff:33', 'expecthost:B RingMod:1', 'expecthost:B Resonance:12', 'expecthost:C Cutoff:9',
            'expecthost:A Cutoff:77', 'expecthost:A RingMod:0', 'expect:130:77', 'expect:241:0', 'expect:239:0',
            'expect:201:3', 'expecthost: LFO 1 Sync A:3', 'expecthost: PerfSelectedSlot:0',
            'sethost: PerfSelectedSlot:1', 'render:150', 'expect:130:33', 'expect:131:12', 'expect:241:1',
            f'dump:{out}/migration-load-dump.json'])
        # Negative control: the same load and check against a value the session
        # does not hold must fail, so the migration check can fail at all.
        run('control-migration-wrong-value', ['render:20', f'load:{args.migration}', 'render:200',
                                              'expecthost:B Cutoff:34'], expect_exit=1)

    print(f'HOST_SURFACE_BEHAVIOUR RESULT failures={len(failures)} {" ".join(failures)}')
    return 1 if failures else 0


if __name__ == '__main__':
    raise SystemExit(main())
