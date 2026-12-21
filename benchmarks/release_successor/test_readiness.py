import json
import unittest
from unittest.mock import Mock, patch

import readiness
import real_intake
import request
import scoring
from role_resolution import MissingRole


class ReadinessTests(unittest.TestCase):
    def setUp(self):
        frozen = request.sha(b"old")
        spec = b"amended specification"
        v2 = request.canonical({"spec_sha256": frozen})
        preflight = b"v2 reader"
        raw = request.canonical(
            {
                "format": "release-spec-binding-v1",
                "v2_manifest_sha256": request.sha(v2),
                "v2_preflight_sha256": request.sha(preflight),
                "frozen_spec_sha256": frozen,
                "spec_sha256": request.sha(spec),
            }
        )
        self.resolver = Mock()
        self.resolver.validate_pre_capture_metadata.return_value = (
            json.dumps(
                {
                    "manifest_sha256": "a" * 64,
                    "store_id": "lab",
                    "reservation_sha256": "b" * 64,
                }
            ).encode(),
            {0},
            {},
        )
        self.verify_store = Mock(return_value=True)
        coverage = {
            "families": [
                {"family": name, "cells": [(name, "case", "nominal")], "reasons": []}
                for name in scoring.FAMILIES
            ]
        }
        self.args = dict(
            phase="calibration",
            scope="pre-capture",
            resolver=self.resolver,
            binding_raw=raw,
            binding_sha256=request.sha(raw),
            v2_manifest=v2,
            v2_preflight=preflight,
            spec=spec,
            coverage=coverage,
            now_ns=123,
            metadata={},
            verify_store=self.verify_store,
        )

    def test_pre_capture_checks_store_without_scoring_or_authorizing(self):
        report = readiness.inspect(**self.args)
        self.assertEqual(report["status"], "ready")
        self.assertEqual(report["score_status"], "not-run")
        self.assertFalse(report["authorizes_run"])
        self.verify_store.assert_called_once()
        self.resolver.replay_accepted_cells.assert_not_called()

    def test_missing_and_mismatched_metadata_are_distinct(self):
        self.resolver.validate_pre_capture_metadata.side_effect = MissingRole(
            "role missing"
        )
        self.assertEqual(readiness.inspect(**self.args)["status"], "blocked")
        self.resolver.validate_pre_capture_metadata.side_effect = ValueError(
            "pin mismatch"
        )
        self.assertEqual(readiness.inspect(**self.args)["status"], "invalid")
        self.verify_store.assert_not_called()

    def test_missing_store_or_geometry_cannot_be_ready(self):
        self.verify_store.return_value = False
        self.assertEqual(readiness.inspect(**self.args)["status"], "blocked")
        self.verify_store.reset_mock()
        self.args["coverage"]["families"][0]["cells"] = []
        self.assertEqual(readiness.inspect(**self.args)["status"], "blocked")
        self.verify_store.assert_not_called()

    def test_held_out_requires_qualification(self):
        result = readiness.inspect(**(self.args | {"phase": "held-out"}))
        self.assertEqual(result["status"], "blocked")
        self.resolver.validate_qualification.assert_not_called()

    def test_post_capture_keeps_score_verdict_and_historical_time(self):
        args = self.args | {"scope": "post-capture", "post": {"operation_time_ns": 10}}
        with patch.object(readiness, "_post_capture") as replay:
            for value, expected in (
                ("pass", "ready"),
                ("fail", "blocked"),
                ("inconclusive", "blocked"),
            ):
                replay.return_value = {"status": value}
                report = readiness.inspect(**args)
                self.assertEqual(
                    (report["status"], report["score_status"]), (expected, value)
                )
                self.assertFalse(report["authorizes_run"])
            replay.side_effect = real_intake.MissingEvidence("capture missing")
            self.assertEqual(readiness.inspect(**args)["status"], "blocked")
        self.assertEqual(
            self.resolver.validate_pre_capture_metadata.call_args.kwargs["now_ns"], 10
        )

    def test_post_capture_cannot_replay_before_journal_matches(self):
        original = b'{"value": 1}'
        index = b"accepted index"
        self.resolver.validate_evidence_acceptance.return_value = (
            original,
            b"manifest",
            b"",
            b"",
            b"",
            index,
            (),
        )
        metadata = dict(
            trust_bytes=b"trust",
            expected_trust_sha256="c" * 64,
            expected_phase="calibration",
            expected_conditions_sha256="d" * 64,
            expected_lab_conditions_sha256="e" * 64,
            scorer=Mock(),
            artifact_scope={},
        )
        post = {
            "request_sha256": request.sha(original),
            "journal_bytes": b"journal",
            "journal_sha256": "a" * 64,
            "cell_bindings": {},
            "verify_custody": Mock(),
            "process_observations": {},
            "matrix_sha256": "2" * 64,
        }
        with patch.object(real_intake, "verify_journal") as verify, patch.object(
            real_intake, "audit_replay", return_value={}
        ):
            verify.side_effect = real_intake.MissingEvidence("capture missing")
            with self.assertRaises(real_intake.MissingEvidence):
                readiness._post_capture(
                    self.resolver, post, metadata, [], original, {0}, {}, 123
                )
            self.resolver.replay_accepted_cells.assert_not_called()
            verify.side_effect = None
            verify.return_value = set()
            self.resolver.replay_accepted_cells.return_value = {}
            readiness._post_capture(
                self.resolver, post, metadata, [], original, {0}, {}, 123
            )
        self.assertEqual(
            self.resolver.replay_accepted_cells.call_args.kwargs[
                "expected_evidence_index_sha256"
            ],
            request.sha(index),
        )
