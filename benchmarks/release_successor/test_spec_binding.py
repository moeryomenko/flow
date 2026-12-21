import unittest

import request
import spec_binding


class SpecBindingTests(unittest.TestCase):
    def setUp(self):
        self.frozen = request.sha(b"old specification")
        self.inputs = {
            "v2_manifest": request.canonical({"spec_sha256": self.frozen}),
            "v2_preflight": b"v2 reader",
            "spec": b"amended specification",
        }
        self.document = {
            "format": "release-spec-binding-v1",
            "v2_manifest_sha256": request.sha(self.inputs["v2_manifest"]),
            "v2_preflight_sha256": request.sha(self.inputs["v2_preflight"]),
            "frozen_spec_sha256": self.frozen,
            "spec_sha256": request.sha(self.inputs["spec"]),
        }

    def test_bind_old_and_current_specifications(self):
        raw = request.canonical(self.document)
        binding = spec_binding.validate(raw, request.sha(raw), **self.inputs)
        self.assertEqual(binding.frozen_spec_sha256, self.frozen)
        self.assertEqual(binding.spec_sha256, request.sha(self.inputs["spec"]))

    def test_reject_unpinned_binding_or_mismatched_bytes(self):
        raw = request.canonical(self.document)
        with self.assertRaises(ValueError):
            spec_binding.validate(raw, "0" * 64, **self.inputs)
        for field in self.inputs:
            with self.subTest(field=field), self.assertRaises(ValueError):
                spec_binding.validate(
                    raw, request.sha(raw), **(self.inputs | {field: b"other"})
                )

    def test_reject_unrelated_frozen_spec_even_with_valid_outer_pin(self):
        raw = request.canonical(self.document | {"frozen_spec_sha256": "0" * 64})
        with self.assertRaises(ValueError):
            spec_binding.validate(raw, request.sha(raw), **self.inputs)
