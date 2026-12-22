"""Diagnostic fixtures only. No lab authority or performance measurements."""

import os
from pathlib import Path
import tempfile
import unittest

import real_intake
import readiness
import request
import role_resolution as roles
import scoring
import test_plan_binding  # Install frozen scorer import paths.
import sample_design
import test_real_intake
import test_signed_root


class OfflinePath(unittest.TestCase):
    def resolver(self, names, contents=None):
        contents = contents or {}
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        fd = os.open(tmp.name, os.O_RDONLY | os.O_DIRECTORY)
        self.addCleanup(os.close, fd)
        objects = []
        for i, name in enumerate(names):
            path = str(i)
            raw = contents.get(name, b"x")
            if name in contents:
                (Path(tmp.name) / path).write_bytes(raw)
            objects.append(dict(role=name, path=path, sha256=request.sha(raw)))
        return roles.RoleResolver(
            fd,
            request.canonical(dict(format="release-inputs-v3", objects=objects)),
            max_map_bytes=100000,
            max_file_bytes=10000,
            max_total_bytes=100000,
        )

    def setUp(self):
        v2 = (
            Path(__file__).resolve().parents[1] / "release-manifest.json"
        ).read_bytes()
        self.manifest = request.parse(v2)
        preflight, spec = b"fixture reader", b"fixture amendment"
        raw = request.canonical(
            dict(
                format="release-spec-binding-v1",
                v2_manifest_sha256=request.sha(v2),
                v2_preflight_sha256=request.sha(preflight),
                frozen_spec_sha256=self.manifest["spec_sha256"],
                spec_sha256=request.sha(spec),
            )
        )
        metadata = dict.fromkeys(
            (
                "trust_bytes expected_trust_sha256 expected_conditions_sha256 "
                "expected_lab_conditions_sha256 effective_blocks expected_real_owner_key_id "
                "expected_real_custodian_key_id scorer artifact_scope arm_binary_roles "
                "trusted_preflight trusted_checkout"
            ).split()
        )
        self.args = dict(
            binding_raw=raw,
            binding_sha256=request.sha(raw),
            v2_manifest=v2,
            spec=spec,
            v2_preflight=preflight,
            metadata=metadata,
            now_ns=19,
            verify_store=lambda **kw: self.fail("unexpected store call"),
        )

    def assert_boundary(self, args, resolver, status, reason, *, read_bytes=0):
        remaining = resolver._remaining
        result = readiness.inspect(**args, resolver=resolver)
        self.assertEqual(result["status"], status)
        self.assertEqual(result["reasons"], [reason])
        self.assertEqual(result["score_status"], "not-run")
        self.assertEqual(result["authority_status"], "not-checked")
        self.assertFalse(result["authorizes_run"])
        self.assertEqual(resolver._remaining, remaining - read_bytes)
        return result

    def test_incomplete_planner_stops_before_role_reads(self):
        coverage = scoring.derive_coverage(
            self.manifest,
            sample_design.designs(self.manifest["lab"]["effective_llc_bytes"]),
        )
        self.assertEqual(sum(len(row["cells"]) for row in coverage["families"]), 54)
        for phase in ("calibration", "held-out"):
            for scope in ("pre-capture", "post-capture"):
                with self.subTest(phase=phase, scope=scope):
                    self.assert_boundary(
                        dict(self.args, phase=phase, scope=scope, coverage=coverage),
                        self.resolver([]),
                        "blocked",
                        "incomplete release geometry: saturated-smt",
                    )

    def test_role_coverage_reaches_signature_verification(self):
        # Shape only. Signed controls here reach admission signatures.
        cells = [(f, "fixture", "low") for f in scoring.FAMILIES]
        shape = dict(families=[dict(family=c[0], cells=[c], reasons=[]) for c in cells])
        fixture = test_signed_root.SignedRootTests()
        self.addCleanup(fixture.doCleanups)
        fixture.setUp()
        network = "network-observation-index"
        for phase in ("calibration", "held-out"):
            signed = request.canonical(dict(fixture.request, phase=phase))
            owner = request.parse(fixture.signed("owner", signed, phase))
            owner["signature"] = "0" * 128
            contents = {
                "request": signed,
                "owner-decision": request.canonical(owner),
                "custodian-decision": fixture.signed("custodian", signed, phase),
            }
            trust = request.canonical(dict(fixture.trust, mode="real", phase=phase))
            metadata = dict(
                self.args["metadata"],
                trust_bytes=trust,
                expected_trust_sha256=request.sha(trust),
            )
            for scope in ("pre-capture", "post-capture"):
                with self.subTest(phase=phase, scope=scope):
                    args = dict(
                        self.args,
                        phase=phase,
                        scope=scope,
                        coverage=shape,
                        metadata=metadata,
                        now_ns=21 if scope == "post-capture" else 19,
                        post=(
                            dict(operation_time_ns=10)
                            if scope == "post-capture"
                            else None
                        ),
                    )
                    selection = dict(phase=phase, scope=scope, cells=cells)
                    names = roles.required_phase_roles(**selection)
                    full = self.resolver(names, contents)
                    full.require_phase_roles(**selection)
                    self.assert_boundary(
                        args,
                        full,
                        "invalid",
                        "signature verification failed or backend unavailable",
                        read_bytes=sum(map(len, contents.values())),
                    )
                    self.assert_boundary(
                        dict(args, binding_sha256=request.sha(b"wrong")),
                        self.resolver(names, contents),
                        "invalid",
                        "successor specification binding pin mismatch",
                    )
                    synthetic = request.canonical(dict(fixture.trust, phase=phase))
                    self.assert_boundary(
                        dict(
                            args,
                            metadata=dict(
                                metadata,
                                trust_bytes=synthetic,
                                expected_trust_sha256=request.sha(synthetic),
                            ),
                        ),
                        self.resolver(names, contents),
                        "invalid",
                        "trust format or mode mismatch",
                        read_bytes=sum(map(len, contents.values())),
                    )
                    extra = (
                        network
                        if scope == "pre-capture"
                        else roles.cell_role("score-plan", "extra", "case", "load")
                    )
                    extra_map = self.resolver(names + (extra,), contents)
                    with self.assertRaisesRegex(ValueError, "^role set mismatch$"):
                        extra_map.require_phase_roles(**selection)
                    self.assert_boundary(
                        args, extra_map, "invalid", "role set mismatch"
                    )
                    missing_role = network if scope == "post-capture" else "request"
                    missing = self.resolver(
                        tuple(n for n in names if n != missing_role), contents
                    )
                    reason = f"role set mismatch: missing {missing_role}"
                    with self.assertRaisesRegex(roles.MissingRole, reason):
                        missing.require_phase_roles(**selection)
                    self.assert_boundary(args, missing, "blocked", reason)

    def test_diagnostic_manifest_reaches_real_metadata_for_each_phase_and_scope(self):
        fixture = test_signed_root.SignedRootTests()
        self.addCleanup(fixture.doCleanups)
        fixture.setUp()
        cells = [("file", "fixture", "near-knee"), ("scan", "fixture", "nominal")]
        v2 = self.args["v2_manifest"]
        preflight = self.args["v2_preflight"]
        for phase in ("calibration", "held-out"):
            manifest = {
                "format": (
                    "release-calibration-manifest-v3"
                    if phase == "calibration"
                    else "release-manifest-v3"
                ),
                "v2_manifest_sha256": request.sha(v2),
                "candidate_revision": fixture.trust["candidate_revision"],
                "candidate_tree": fixture.trust["candidate_tree"],
                "methodology_sha256": self.manifest["methodology_sha256"],
                "spec_sha256": request.sha(self.args["spec"]),
                "quality": self.manifest["quality"],
                "cells": [
                    dict(
                        family=family,
                        case=case,
                        load=load,
                        geometry={"fixture": case},
                        controls={"fixture": True},
                        objective={"kind": "guardrails"},
                        classes=["foreground"],
                        score_plan_sha256="a" * 64,
                        evidence_schema="release-evidence-v3",
                        **(
                            {"qualification_sha256": "b" * 64}
                            if phase == "held-out"
                            else {}
                        ),
                    )
                    for family, case, load in cells
                ],
            }
            raw_manifest = request.canonical(manifest)
            manifest_pin = request.sha(raw_manifest)
            trust = request.canonical(
                dict(
                    fixture.trust,
                    mode="real",
                    phase=phase,
                    phase_manifest_sha256=manifest_pin,
                    v2_manifest_sha256=request.sha(v2),
                    v2_preflight_sha256=request.sha(preflight),
                )
            )
            signed = request.canonical(
                dict(fixture.request, phase=phase, manifest_sha256=manifest_pin)
            )
            root = {
                "request": signed,
                "owner-decision": fixture.signed("owner", signed, phase),
                "custodian-decision": fixture.signed("custodian", signed, phase),
            }
            contents = {
                **root,
                "phase-manifest": raw_manifest,
                "v2-manifest": v2,
            }
            metadata = dict(
                self.args["metadata"],
                trust_bytes=trust,
                expected_trust_sha256=request.sha(trust),
            )
            for scope in ("pre-capture", "post-capture"):
                with self.subTest(phase=phase, scope=scope):
                    args = dict(
                        self.args,
                        diagnostic=True,
                        phase=phase,
                        scope=scope,
                        metadata=metadata,
                        post=(
                            dict(operation_time_ns=10)
                            if scope == "post-capture"
                            else None
                        ),
                    )
                    names = roles.required_phase_roles(phase, scope, cells)
                    result = self.assert_boundary(
                        args,
                        self.resolver(names, contents),
                        "invalid",
                        "role missing or pin mismatch",
                        read_bytes=2 * len(raw_manifest)
                        + len(v2)
                        + sum(map(len, root.values())),
                    )
                    self.assertEqual(result["diagnostic_cells"], cells)
                    self.assert_boundary(
                        args,
                        self.resolver(names, contents | {"phase-manifest": b"{}"}),
                        "invalid",
                        "role missing or pin mismatch",
                    )
                    self.assert_boundary(
                        dict(
                            args,
                            metadata=dict(metadata, expected_trust_sha256="f" * 64),
                        ),
                        self.resolver(names, contents),
                        "invalid",
                        "trust pin mismatch",
                    )
                    self.assert_boundary(
                        args,
                        self.resolver(
                            tuple(n for n in names if n != "request"), contents
                        ),
                        "blocked",
                        "role set mismatch: missing request",
                        read_bytes=len(raw_manifest),
                    )

    def test_journal_to_independence(self):
        fixture = test_real_intake.RealIntakeTests()
        self.addCleanup(fixture.doCleanups)
        fixture.setUp()
        unused = fixture.verify(fixture.journal)
        cell = fixture.args["cells"][0]
        record = request.parse(fixture.args["original"])
        pair = dict(
            id="p1",
            order="fixed-first",
            arms={},
            arm_descriptor=dict(adapter="native-blocks", geometry=dict(blocks=1)),
        )
        effective = request.sha(bytes.fromhex("b" * 64))
        obs = {}
        for i, arm in enumerate(("fixed", "candidate")):
            pair["arms"][arm] = dict(
                matched=True,
                observed_effective_work_sha256=effective,
                started_monotonic_ns=1 + i * 3,
                finished_monotonic_ns=2 + i * 3,
            )
            obs[arm] = [
                dict(
                    host_id="h",
                    boot_id="b",
                    process_id=str(i + 1),
                    start_ns=1 + i * 3,
                    end_ns=2 + i * 3,
                )
            ]
        population = dict(population_complete=True, hard_failures=[])
        results = {
            cell: dict(
                replay=dict(primary=[pair], reserve=[], status="pass"),
                population_audit=population,
            )
        }

        def audit(observations):
            return real_intake.audit_replay(record, {0}, unused, results, observations)[
                cell
            ]

        bound = {(cell, "p1"): obs}
        self.assertEqual(audit(bound), dict(status="pass", reasons=[]))
        self.assertEqual(audit({})["status"], "inconclusive")
        obs["candidate"][0]["start_ns"] = 1
        self.assertEqual(audit(bound)["status"], "inconclusive")
        population["hard_failures"] = ["fixture"]
        self.assertEqual(audit(bound)["status"], "fail")
