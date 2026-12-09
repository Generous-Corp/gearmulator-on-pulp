#!/usr/bin/env python3
"""Exercise inherited metadata and reject stale generated source receipts."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

from generate_nodal_parameter_text import generate


class MetadataGeneration(unittest.TestCase):
    def test_boolean_metadata_inherits_and_overrides_source_defaults(self):
        with tempfile.TemporaryDirectory() as temporary:
            source = Path(temporary) / 'parameters.json'
            data = {
                'parameterdescriptiondefaults': {'min': 0, 'max': 1, 'default': 0,
                    'toText': 'toggle', 'isBool': True, 'isBipolar': False},
                'parameterdescriptions': [
                    {'name': 'Toggle', 'displayName': 'Enabled', 'index': 1},
                    {'name': 'Signed', 'index': 2, 'isBool': False, 'isBipolar': True}],
                'controllerMap': [], 'valuelists': {'toggle': ['Off', 'On']}}
            source.write_text(json.dumps(data))
            text = generate(source)
            self.assertIn('{"Toggle", "Enabled", 0, 1, 0, 1, nodal_text_toggle, true, false}', text)
            self.assertIn('{"Signed", "Signed", 0, 1, 0, 2, nodal_text_toggle, false, true}', text)
            del data['parameterdescriptiondefaults']['isBool']
            del data['parameterdescriptiondefaults']['isBipolar']
            source.write_text(json.dumps(data))
            self.assertIn('{"Toggle", "Enabled", 0, 1, 0, 1, nodal_text_toggle, false, false}', generate(source))

    def test_inheritance_signed_default_and_stale_source(self):
        with tempfile.TemporaryDirectory() as temporary:
            source = Path(temporary) / 'parameters.json'
            output = Path(temporary) / 'metadata.hpp'
            data = {
                'parameterdescriptiondefaults': {'min': 0, 'max': 8, 'default': 3,
                                                 'toText': 'numeric', 'isBipolar': False},
                'parameterdescriptions': [{'name': 'Inherited', 'index': 11},
                                          {'name': 'Override', 'index': 12, 'min': -4, 'max': 4, 'default': -2}],
                'controllerMap': [{'cc': 17, 'param': 'Inherited'}],
                'valuelists': {'numeric': [str(i) for i in range(9)]}}
            source.write_text(json.dumps(data))
            text = generate(source)
            self.assertIn('{"Inherited", "Inherited", 0, 8, 3, 11,', text)
            self.assertIn('{"Override", "Override", -4, 4, -2, 12,', text)
            self.assertIn('{17, "Inherited"}', text)
            output.write_text(text)
            command = [sys.executable, str(Path(__file__).with_name('generate_nodal_parameter_text.py')),
                       str(source), str(output), '--check']
            self.assertEqual(subprocess.run(command, capture_output=True).returncode, 0)
            data['parameterdescriptions'][0]['max'] = 7
            source.write_text(json.dumps(data))
            self.assertNotEqual(subprocess.run(command, capture_output=True).returncode, 0)
            del data['parameterdescriptiondefaults']['default']
            data['parameterdescriptions'] = [{'name': 'Bipolar', 'index': 21, 'min': -128, 'max': 127,
                                              'isBipolar': True}, {'name': 'Minimum', 'index': 22, 'min': 2}]
            source.write_text(json.dumps(data))
            text = generate(source)
            self.assertIn('{"Bipolar", "Bipolar", -128, 127, 0,', text)
            self.assertIn('{"Minimum", "Minimum", 2, 8, 2,', text)


if __name__ == '__main__':
    unittest.main()
