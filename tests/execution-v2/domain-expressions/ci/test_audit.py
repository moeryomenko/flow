#!/usr/bin/env python3
"""Tests for the CI evidence gate; these do not simulate public Flow."""
import json
from pathlib import Path
import tempfile
import unittest
import run_installed as ci

class EvidenceGate(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.prefix = self.root / 'relocated-prefix'
        self.source = self.root / 'source'
        self.kit = self.root / 'kit'
        self.producer = self.root / 'producer'
        self.prod_file = self.root / 'producer.json'
        self.cons_file = self.root / 'consumer.json'
        self.prod = [{'directory': str(self.producer), 'file': 'profile-guard.cpp',
                      'arguments': ['g++', '-std=c++26', '-fsanitize=thread', '-c', 'profile-guard.cpp']}]
        self.cons = [{'directory': str(self.root), 'file': source,
                      'arguments': ['g++', '-std=c++26', '-fsanitize=thread', '-isystem',
                                    str(self.prefix / 'include'), '-c', source]}
                     for source in ('public-domains.cpp', 'public-calls35.cpp',
                                    *(f'domain-{n}.cpp' for n in range(254, 259)))]
    def audit(self):
        self.prod_file.write_text(json.dumps(self.prod))
        self.cons_file.write_text(json.dumps(self.cons))
        return ci.audit_commands(self.prod_file, self.cons_file, self.prefix,
                                 self.source, self.kit, self.producer, 'thread', 26)
    def test_incomplete_oracle_inventory_is_rejected(self):
        for missing in ('flow_actual_calls67', 'flow_repro_literal_lifetime'):
            names = {'shared-literals-current'}
            for mode in ('actual', 'literal'):
                names.update(f'flow_{mode}_{case}' for case in ci.ORACLE_CASES)
                names.update(f'flow_repro_{mode}_{case}' for case in ci.REDUCTIONS)
            names.remove(missing)
            with self.assertRaisesRegex(ValueError, missing):
                ci.audit_oracles(names, self.root)
    def test_instrumented_installed_consumer_is_accepted(self):
        self.assertEqual(self.audit()['public_translation_units'], 7)
    def test_missing_counterexample_is_rejected(self):
        self.cons.pop(1)
        with self.assertRaisesRegex(ValueError, 'missing real public'):
            self.audit()
    def test_missing_boundary_is_rejected(self):
        self.cons.pop()
        with self.assertRaisesRegex(ValueError, 'missing real public'):
            self.audit()
    def test_uninstrumented_boundary_is_rejected(self):
        self.cons[-1]['arguments'].remove('-fsanitize=thread')
        with self.assertRaisesRegex(ValueError, 'sanitizer mismatch'):
            self.audit()
    def test_uninstrumented_counterexample_is_rejected(self):
        self.cons[1]['arguments'].remove('-fsanitize=thread')
        with self.assertRaisesRegex(ValueError, 'sanitizer mismatch'):
            self.audit()
    def test_uninstrumented_producer_is_rejected(self):
        self.prod[0]['arguments'].remove('-fsanitize=thread')
        with self.assertRaisesRegex(ValueError, 'sanitizer mismatch'):
            self.audit()
    def test_source_header_leak_is_rejected(self):
        self.cons[0]['arguments'] += ['-I' + str(self.source / 'include')]
        with self.assertRaisesRegex(ValueError, 'overlay leaked'):
            self.audit()
    def test_lab_helper_overlay_is_rejected(self):
        self.cons[0]['arguments'] += ['-isystem', str(self.kit / 'include')]
        with self.assertRaisesRegex(ValueError, 'overlay leaked'):
            self.audit()
    def test_language_downgrade_is_rejected(self):
        self.cons[0]['arguments'][1] = '-std=c++23'
        with self.assertRaisesRegex(ValueError, 'standard mismatch'):
            self.audit()
    def test_disabling_flags_are_rejected(self):
        self.cons[0]['arguments'] += ['-fno-sanitize=all']
        with self.assertRaisesRegex(ValueError, 'disabling'):
            self.audit()
    def test_missing_public_target_is_rejected(self):
        self.cons[0]['file'] = 'engine.cpp'
        with self.assertRaisesRegex(ValueError, 'missing real public'):
            self.audit()

if __name__ == '__main__':
    unittest.main()
