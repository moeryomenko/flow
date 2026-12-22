"""Controls for the active budgeted release contract."""

import copy
import unittest

import evidence_policy
import metric_registry
import readiness
import request
import scoring
import smt_arm
import smt_score
import test_offline_path
from test_plan_binding import score
from test_smt_score import inputs as smt_inputs


def coverage_for_control(frozen):
    coverage = scoring.derive_coverage(
        frozen,
        test_offline_path.sample_design.designs(frozen["lab"]["effective_llc_bytes"]),
    )
    for row in coverage["families"]:
        if row["family"] == "saturated-smt":
            row["cells"] = [
                ("saturated-smt", "scalar-integer/siblings", load)
                for load in ("nominal", "near-knee", "overload")
            ]
            row["reasons"] = []
    return coverage


def policy_for(cells):
    return {
        "format": "release-evidence-policy-v1",
        "phases": [
            {
                "phase": phase,
                "role_bytes": 6_000_000,
                "external_bytes": 4_000_000,
                "cells": [
                    dict(
                        zip(("family", "case", "load"), cell),
                        arm_capture_bytes=1_500_000,
                    )
                    for cell in cells
                ],
            }
            for phase in evidence_policy.PHASES
        ],
    }


class EvidencePolicyTests(unittest.TestCase):
    def setUp(self):
        fixture = test_offline_path.OfflinePath()
        self.addCleanup(fixture.doCleanups)
        fixture.setUp()
        self.fixture = fixture
        self.coverage = coverage_for_control(fixture.manifest)
        self.cells = readiness._release_cells(self.coverage)
        self.assertEqual(len(self.cells), 57)

    def verify(self, policy):
        raw = request.canonical(policy)
        return evidence_policy.validate(raw, request.sha(raw), self.cells)

    def test_budget_counts_both_phases_and_preserves_exact_cell_order(self):
        policy = policy_for(self.cells)
        first = self.verify(policy)
        total = sum(
            roles + external + sum(cap.phase_bytes for cap in caps.values())
            for roles, external, caps in first.values()
        )
        policy["phases"][-1]["external_bytes"] += (
            evidence_policy.MAX_EVIDENCE_BYTES - total
        )
        self.assertEqual(len(self.verify(policy)["held-out"][2]), 57)
        policy["phases"][-1]["external_bytes"] += 1
        with self.assertRaisesRegex(ValueError, "exceed 5 GB"):
            self.verify(policy)

        changed = policy_for(self.cells)
        changed["phases"][1]["cells"][:2] = reversed(changed["phases"][1]["cells"][:2])
        with self.assertRaisesRegex(ValueError, "coverage or order"):
            self.verify(changed)

    def test_budgeted_inspect_checks_caps_before_opening_roles(self):
        policy = policy_for(self.cells)
        frozen_binding = request.parse(self.fixture.args["binding_raw"])

        def inspect(policy, phase, scope, *, missing=False, post=None):
            raw = request.canonical(policy)
            binding = request.canonical(
                frozen_binding
                | {
                    "format": "release-spec-binding-v2",
                    "evidence_policy_sha256": request.sha(raw),
                }
            )
            resolver = self.fixture.resolver([])
            before = resolver._remaining
            report = readiness.inspect(
                **(
                    self.fixture.args
                    | {
                        "resolver": resolver,
                        "phase": phase,
                        "scope": scope,
                        "coverage": self.coverage,
                        "binding_raw": binding,
                        "binding_sha256": request.sha(binding),
                        "evidence_policy_raw": None if missing else raw,
                        "post": post,
                    }
                )
            )
            self.assertEqual(before, resolver._remaining)
            self.assertEqual(report["score_status"], "not-run")
            self.assertFalse(report["authorizes_run"])
            return report

        oversized = copy.deepcopy(policy)
        oversized["phases"][-1]["cells"][-1]["arm_capture_bytes"] = 5_000_000_000
        for phase in evidence_policy.PHASES:
            for scope in ("pre-capture", "post-capture"):
                post = {"operation_time_ns": 10} if scope == "post-capture" else None
                with self.subTest(phase=phase, scope=scope):
                    missing = inspect(policy, phase, scope, missing=True, post=post)
                    self.assertEqual(missing["status"], "blocked")
                    self.assertEqual(
                        missing["reasons"],
                        [
                            "independently pinned release evidence policy required",
                        ],
                    )
                    invalid = inspect(oversized, phase, scope, post=post)
                    self.assertEqual(invalid["status"], "invalid")
                    self.assertEqual(
                        invalid["reasons"], ["release evidence budgets exceed 5 GB"]
                    )
                    blocked = inspect(policy, phase, scope, post=post)
                    self.assertEqual(blocked["status"], "blocked")
                    self.assertIn("missing", blocked["reasons"][0])
                    self.assertEqual(
                        blocked["evidence_budget"]["campaign_bytes"], 4_124_000_000
                    )
        low_roles = copy.deepcopy(policy)
        low_roles["phases"][0]["role_bytes"] = 100
        report = inspect(low_roles, "calibration", "pre-capture")
        self.assertEqual(
            report["reasons"], ["role resolver exceeds the approved phase budget"]
        )
        limits = {
            cell: {"max_capture_bytes": 1, "max_total_bytes": 18_000_000}
            for cell in self.cells
        }
        limits[self.cells[0]]["max_total_bytes"] += 1
        report = inspect(
            policy,
            "calibration",
            "post-capture",
            post={"operation_time_ns": 10, "cell_bindings": limits},
        )
        self.assertEqual(
            report["reasons"],
            ["release capture limits exceed the approved cell budget"],
        )
        report = inspect(
            policy,
            "calibration",
            "post-capture",
            post={"operation_time_ns": 10, "journal_bytes": b"x" * 4_000_000},
        )
        self.assertEqual(
            report["reasons"], ["independent release inputs exceed phase byte budget"]
        )

    def test_valid_smt_plan_has_necessary_current_capacity(self):
        plan, cell, _ = smt_inputs()
        geometry = cell["geometry"]
        geometry.update(
            warmup_ns=1_000_000_000,
            measurement_ns=2_000_000_000,
            offers_per_block={"ts": 20_000},
        )
        common = plan["settings"]["block_controls"]
        common.update(
            warmup_ns=geometry["warmup_ns"],
            measurement_ns=geometry["measurement_ns"],
            offered_per_core_per_second=10_000,
        )
        cell["controls"] = plan["settings"]
        build = None
        for slot in plan["primary"]:
            descriptor = slot["arm_descriptor"]
            descriptor.update(geometry=geometry, controls=plan["settings"])
            build = descriptor["build"]
            pins = []
            for block in descriptor["blocks"]:
                block["controls"].update(common)
                pins.append(
                    request.sha(
                        request.canonical(
                            smt_arm._project({"geometry": geometry}, block)
                        )
                    )
                )
            descriptor["ledger_sequence_sha256"] = smt_score.combined_digest(pins)
            descriptor["effective_work_sha256"] = smt_score.combined_digest(
                sorted(pins)
            )
            slot["ledger_sha256"] = request.sha(request.canonical(descriptor))
        raw = request.canonical(plan)
        pin = request.sha(raw)
        validated = scoring.validate_score_plan(
            score,
            raw,
            pin,
            cell | {"score_plan_sha256": pin},
            "calibration",
            (cell["family"], cell["case"], cell["load"]),
            build,
        )
        self.assertEqual(
            metric_registry.require_scheduled_capacity(score, validated), 10_000
        )

    def test_new_qualification_binds_only_current_registry_and_claims(self):
        plan, cell, _ = smt_inputs("held-out")
        qual = {
            "format": "release-qualification-v4",
            **{
                name: cell[name]
                for name in (
                    "family",
                    "case",
                    "load",
                    "geometry",
                    "controls",
                    "classes",
                    "objective",
                )
            },
            "metric_registry": metric_registry.BUDGETED_VERSION,
            "metric_requirements": metric_registry.derive(score, plan, budgeted=True),
            "independence_rules": scoring._INDEPENDENCE,
            "calibration_evidence_sha256": "1" * 64,
            "calibration_manifest_sha256": "2" * 64,
        }

        def validate(value, budgeted):
            return scoring.validate_qualification(
                value, cell, scorer=score, plan=plan, budgeted=budgeted
            )

        self.assertEqual(validate(qual, True), [])
        self.assertIn("unsupported metric registry", validate(qual, False))
        qual["metric_requirements"] = metric_registry.derive(score, plan)
        self.assertIn("metric requirements differ from registry", validate(qual, True))

    def test_active_registry_does_not_require_legacy_tails(self):
        plan, _, _ = smt_inputs()
        legacy = metric_registry.derive(score, plan)
        active = metric_registry.derive(score, plan, budgeted=True)
        self.assertEqual(
            [entry["metric"] for entry in legacy if entry not in active],
            list(metric_registry.LEGACY_EXTREME_TAILS),
        )
        self.assertTrue(any(entry["metric"] == "p99" for entry in active))
        with self.assertRaisesRegex(ValueError, "cannot reach required population"):
            metric_registry.require_scheduled_capacity(score, plan)

        rendered = scoring._budgeted_report(
            {
                "tail_floors": score.TAIL_FLOORS,
                "ranks": [{"p99": 10, "p99.99": 12, "p99.999": 14}],
            }
        )
        self.assertEqual(
            rendered, {"tail_floors": {"p99": 10_000}, "ranks": [{"p99": 10}]}
        )


if __name__ == "__main__":
    unittest.main()
