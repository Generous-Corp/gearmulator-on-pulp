#!/usr/bin/env python3
"""Regression proof for header-only REAPER CLAP scan caches and owned lifecycle."""
import json
from pathlib import Path
from types import SimpleNamespace
import tempfile
import unittest
from unittest.mock import patch

import reaper_clap_readiness as readiness

BUNDLE = 'Native Nodal RmlUi Proof.clap'
PLUGIN_ID = 'com.pulp.importer.native-nodal-rml-proof'
HEADER = f'[{BUNDLE}]\n_=0021B9AB2868DD01002D03BD2A68DD01\n'
VALID = HEADER + PLUGIN_ID + '=1|Native Nodal RmlUi Proof (Pulp Importer Proof)\n'
CACHE = 'reaper-clap-macos-aarch64.ini'


class RegistrationTests(unittest.TestCase):
    def test_exact_registration(self):
        self.assertTrue(readiness.registered_clap(VALID, BUNDLE, PLUGIN_ID))

    def test_header_timestamp_incomplete_and_malformed(self):
        for text in ('', HEADER, HEADER + PLUGIN_ID + '=',
                     HEADER + PLUGIN_ID + '=1|', HEADER + PLUGIN_ID + '=failed|Name',
                     '[unfinished', VALID + PLUGIN_ID + '=1|Duplicate\n',
                     '[DEFAULT]\n' + PLUGIN_ID + '=1|Injected\n' + HEADER):
            with self.subTest(text=text):
                self.assertFalse(readiness.registered_clap(text, BUNDLE, PLUGIN_ID))

    def test_other_id_case_substring_and_bundle_do_not_match(self):
        for text in (VALID.replace(PLUGIN_ID, PLUGIN_ID + '-other'),
                     VALID.replace(PLUGIN_ID, PLUGIN_ID.upper()),
                     VALID.replace(BUNDLE, 'Other.clap'),
                     HEADER + 'other=1|' + PLUGIN_ID + '\n'):
            with self.subTest(text=text):
                self.assertFalse(readiness.registered_clap(text, BUNDLE, PLUGIN_ID))


class LifecycleTests(unittest.TestCase):
    def run_session(self, content, *, exit_scan=False, handshake='FX_SHOWN name=Nodal',
                    complete_after_first_sleep=False):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        root = Path(temporary.name)
        portable, output = root / 'portable', root / 'output'
        portable.mkdir()
        output.mkdir()
        (portable / CACHE).write_text(content)
        clock = SimpleNamespace(now=0.0)
        events = []
        status = output / 'status.txt'

        class Process:
            returncode = None
            def poll(self):
                return self.returncode

        class Base:
            def __init__(self, reaper, args):
                self.args, self.reaper = args, reaper
                self.portable, self.reaper_out = portable, portable / 'reaper.out.txt'
                self.proc = None
            def captured_log(self):
                return self.reaper_out.read_text()

        def launch(command, **kwargs):
            process = Process()
            if exit_scan and not events:
                process.returncode = 9
            events.append(('launch', process))
            if len(events) > 1 and handshake is not None:
                status.write_text(handshake)
            return process

        def sleep(duration):
            clock.now += duration
            if complete_after_first_sleep:
                (portable / CACHE).write_text(VALID)

        def stop(process):
            events.append(('stop', process))

        smoke = SimpleNamespace(ReaperSession=Base, stop_reaper_process=stop,
                                log=lambda _: None, EXIT_INCONCLUSIVE=3)
        args = SimpleNamespace(output=output, plugin_id=PLUGIN_ID,
                               plugin_path='/plugins/' + BUNDLE, timeout=2)
        session = readiness.create_clap_session(smoke, Path('/REAPER'), args)
        with patch.object(readiness.subprocess, 'Popen', side_effect=launch), \
             patch.object(readiness.time, 'monotonic', side_effect=lambda: clock.now), \
             patch.object(readiness.time, 'sleep', side_effect=sleep):
            result = session.run_until_fx_shown({}, status, output / 'script.lua')
        receipt = json.loads((output / 'scan-readiness.json').read_text())
        self.assertEqual((output / CACHE).read_text(), (portable / CACHE).read_text())
        self.assertTrue((output / 'scan-host.log').exists())
        return result, receipt, events

    def test_header_timeout_retains_evidence_and_never_relaunches(self):
        result, receipt, events = self.run_session(HEADER)
        self.assertEqual(result, 3)
        self.assertEqual(receipt['status'], 'SCAN_TIMEOUT')
        self.assertEqual([event[0] for event in events], ['launch', 'stop'])
        self.assertEqual(receipt['elapsed_seconds'], 2)

    def test_scan_exit_stops_owned_process_and_does_not_relaunch(self):
        result, receipt, events = self.run_session(HEADER, exit_scan=True)
        self.assertEqual(result, 3)
        self.assertEqual(receipt['status'], 'SCAN_PROCESS_EXITED')
        self.assertEqual(receipt['exit_code'], 9)
        self.assertEqual([event[0] for event in events], ['launch', 'stop'])

    def test_full_registration_then_editor_handshake(self):
        result, receipt, events = self.run_session(VALID)
        self.assertIsNone(result)
        self.assertEqual(receipt['status'], 'REGISTERED')
        self.assertEqual(receipt['elapsed_seconds'], 0.5)
        self.assertEqual([event[0] for event in events], ['launch', 'stop', 'launch'])

    def test_header_waits_until_complete_and_stable(self):
        result, receipt, _ = self.run_session(HEADER, complete_after_first_sleep=True)
        self.assertIsNone(result)
        self.assertEqual(receipt['elapsed_seconds'], 1.0)

    def test_scripted_launch_without_handshake_is_bounded(self):
        result, receipt, events = self.run_session(VALID, handshake=None)
        self.assertEqual(result, 3)
        self.assertEqual(receipt['status'], 'REGISTERED')
        self.assertEqual([event[0] for event in events], ['launch', 'stop', 'launch'])

    def test_registered_cache_is_not_editor_proof(self):
        result, receipt, _ = self.run_session(VALID, handshake='FX_NOT_FOUND matches=0')
        self.assertEqual(result, 3)
        self.assertEqual(receipt['status'], 'REGISTERED')


if __name__ == '__main__':
    unittest.main()
