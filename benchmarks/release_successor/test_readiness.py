import io
import json
import unittest
from contextlib import redirect_stdout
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

    def diagnostic_args(self, phase, cells):
        manifest = request.canonical(
            {"cells": [dict(zip(("family", "case", "load"), cell)) for cell in cells]}
        )
        trust = request.canonical(
            dict(
                format="release-trust-v3",
                mode="real",
                phase=phase,
                phase_manifest_sha256=request.sha(manifest),
            )
        )
        self.resolver.read.return_value = manifest
        return self.args | {
            "phase": phase,
            "coverage": None,
            "diagnostic": True,
            "metadata": {
                "trust_bytes": trust,
                "expected_trust_sha256": request.sha(trust),
                "artifact_scope": {},
                "scorer": Mock(),
            },
        }

    def test_selected_diagnostic_pass_keeps_real_gates_and_scope(self):
        cells = [("file", "fixture", "near-knee"), ("scan", "fixture", "nominal")]
        args = self.diagnostic_args("held-out", cells)
        blocked = readiness.inspect(**args)
        self.assertEqual(blocked["status"], "blocked")
        self.assertEqual(
            blocked["reasons"], ["held-out qualification evidence required"]
        )
        self.resolver.validate_qualification.assert_not_called()
        args["qualifications"] = {cell: {} for cell in cells}
        with patch.object(
            readiness, "_post_capture", return_value={"status": "pass"}
        ) as replay:
            pre = readiness.inspect(**args)
            replay.assert_not_called()
            post = readiness.inspect(
                **args
                | {
                    "scope": "post-capture",
                    "post": {"operation_time_ns": 10},
                }
            )
            self.assertEqual(replay.call_args.args[3], cells)
            self.assertEqual(replay.call_args.args[-1], 123)
        for result in (pre, post):
            self.assertEqual(result["status"], "diagnostic")
            self.assertEqual(result["diagnostic_cells"], cells)
            self.assertFalse(result["authorizes_run"])
        self.assertEqual(pre["score_status"], "not-run")
        self.assertEqual(post["score_status"], "pass")
        calls = self.resolver.validate_qualification.call_args_list
        self.assertEqual([call.kwargs["cell_identity"] for call in calls], cells * 2)
        for call in calls:
            self.assertTrue(call.kwargs["require_v4"])
            self.assertTrue(call.kwargs["allow_partial"])
            self.assertEqual(call.kwargs["expected_mode"], "real")
        self.assertEqual([call.kwargs["now_ns"] for call in calls], [123, 123, 10, 10])
        self.assertEqual(self.verify_store.call_args.kwargs["authority_time_ns"], 10)

    def test_invalid_diagnostic_selection_never_reaches_metadata_or_store(self):
        cell = ("scan", "fixture", "nominal")
        for cells, reason in (
            ([], "invalid diagnostic cell selection"),
            ([("unknown", "fixture", "nominal")], "invalid diagnostic cell selection"),
            ([cell, cell], "duplicate diagnostic cell"),
        ):
            with self.subTest(cells=cells):
                result = readiness.inspect(**self.diagnostic_args("calibration", cells))
                self.assertEqual(result["status"], "invalid")
                self.assertEqual(result["reasons"], [reason])
                self.assertFalse(result["authorizes_run"])
        self.resolver.validate_pre_capture_metadata.assert_not_called()
        self.verify_store.assert_not_called()

    def test_cli_diagnostic_is_opt_in(self):
        cell = ("scan", "fixture", "nominal")
        inputs = self.diagnostic_args("calibration", [cell])
        for key in ("phase", "scope", "diagnostic"):
            del inputs[key]
        with redirect_stdout(io.StringIO()) as output:
            status = readiness.main(
                ["--phase", "calibration", "--scope", "pre-capture", "--diagnostic"],
                trusted_inputs=inputs,
            )
        self.assertEqual(status, 0)
        result = json.loads(output.getvalue())
        self.assertEqual(result["status"], "diagnostic")
        self.assertEqual(result["diagnostic_cells"], [list(cell)])
        self.assertFalse(result["authorizes_run"])
        result = readiness.inspect(**inputs, phase="calibration", scope="pre-capture")
        self.assertEqual(result["status"], "blocked")
        self.assertEqual(result["reasons"], ["missing independent coverage"])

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
