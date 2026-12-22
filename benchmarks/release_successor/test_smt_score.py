"""Successor SMT score-plan and real-designated replay controls."""

import copy
import os
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

import metric_registry
import request
import role_resolution
import scoring
import smt_arm
import smt_payload
import smt_score
import smt_resources
from test_plan_binding import score
from test_smt_arm import data
from test_smt_block import raw
from test_smt_resources import witness as resource_witness


KEY = ("saturated-smt", "scalar", "nominal")
BUILD = dict(revision="1" * 40, tree="2" * 40, manifest_sha256="3" * 64)
ARMS = {"fixed": {"binary_sha256": "4" * 64}, "candidate": {"binary_sha256": "5" * 64}}
MANIFEST = "a" * 64
BUILD_RECEIPT = "b" * 64


def inputs(phase="calibration", *, blocks_per_arm=1, progress=100_000):
    source, _, contrast, _, captures, _ = data()
    geometry = source["geometry"] | {"blocks": blocks_per_arm}
    settings = dict(
        block_controls={
            key: value
            for key, value in source["slots"][0]["blocks"][0]["controls"].items()
            if key not in ("seed", "steps", "policy")
        },
        contrast=contrast,
        progress_budget_ns={"ts": progress},
    )
    plan = dict(
        format="paired-score-plan-v1",
        adapter=smt_score.ADAPTER,
        case=KEY[1],
        load=KEY[2],
        classes=["ts"],
        objective=dict(kind="guardrails", targets=[]),
        settings=settings,
        absolute={},
        primary=[],
        reserve=[],
    )
    count = 6 if phase == "calibration" else 18
    for i in range(count):
        blocks = [
            {
                "controls": source["slots"][0]["blocks"][0]["controls"]
                | {"steps": 25 + i * blocks_per_arm + j}
            }
            for j in range(blocks_per_arm)
        ]
        block_pins = [
            request.sha(
                request.canonical(smt_arm._project({"geometry": geometry}, block))
            )
            for block in blocks
        ]
        order = "candidate-first" if i % 2 else "fixed-first"
        descriptor = dict(
            adapter=smt_score.ADAPTER,
            order=order,
            geometry=geometry,
            controls=settings,
            build=BUILD,
            arms=ARMS,
            blocks=blocks,
            ledger_sequence_sha256=smt_score.combined_digest(block_pins),
            effective_work_sha256=smt_score.combined_digest(sorted(block_pins)),
        )
        plan["primary" if i < 16 else "reserve"].append(
            dict(
                id=f"s{i}",
                order=order,
                ledger_sha256=request.sha(request.canonical(descriptor)),
                arm_descriptor=descriptor,
            )
        )
    cell = dict(
        family=KEY[0],
        case=KEY[1],
        load=KEY[2],
        geometry=geometry,
        controls=settings,
        classes=plan["classes"],
        objective=plan["objective"],
        evidence_schema="release-evidence-v3",
    )
    if phase == "held-out":
        cell["qualification_sha256"] = "c" * 64
    return copy.deepcopy(plan), copy.deepcopy(cell), captures[0]["arms"]


def trace(template, controls, shift, *, submitted=True, resources=False):
    rows = [request.parse(line) for line in template.splitlines()]
    trial, _, task, drop = rows
    trial.update(steps=controls["steps"])
    if submitted:
        for name in (
            "submitted_ns",
            "scheduled_ns",
            "accepted_ns",
            "dispatched_ns",
            "started_ns",
            "ended_ns",
            "retired_ns",
            "settled_ns",
        ):
            task[name] += 10**9
        task["offer"] = 2
        witness = smt_payload.payload(controls, 0, 2)
        task.update(payload_input=witness["input"], payload_output=witness["output"])
        drop.update(offer=1, scheduled_ns=trial["origin_ns"])
    else:
        witness = smt_payload.payload(controls, 0, 1)
        task.update(payload_input=witness["input"], payload_output=witness["output"])
    task["measured_units"] = controls["steps"]
    for row in rows:
        for key in row.keys() & {
            "origin_ns",
            "start_ns",
            "end_ns",
            "submitted_ns",
            "scheduled_ns",
            "accepted_ns",
            "dispatched_ns",
            "started_ns",
            "ended_ns",
            "retired_ns",
            "settled_ns",
            "decided_ns",
        }:
            row[key] += shift
    if resources:
        trial["boundary_resources"] = resource_witness(
            trial["origin_ns"], trial["end_ns"]
        )
    return raw(rows)


def external_resources(block, *, lost=False, wrong_pin=False, high_retention=False):
    boundary = smt_resources.read_boundary(request.parse(block.splitlines()[0]))
    start, end = boundary["interval_ns"]

    def ledger(baseline, gain, losses):
        return dict(
            baseline_bytes=baseline,
            end_bytes=baseline,
            lost_records=losses,
            changes=[
                dict(sequence=0, timestamp_ns=start + 1, delta_bytes=gain),
                dict(sequence=1, timestamp_ns=end - 1, delta_bytes=-gain),
            ],
        )

    return dict(
        format=smt_resources.OBSERVATION_FORMAT,
        capture_sha256="0" * 64 if wrong_pin else request.sha(block),
        interval_ns=[start, end],
        scopes={
            "@run": {
                "cpu_ns": [200, 700],
                "incremental_peak_rss_bytes": ledger(4096, 8192, int(lost)),
                "peak_retained_bytes": ledger(
                    1024, 10240 if high_retention else 2048, 0
                ),
            }
        },
    )


def envelope(plan, phase, slot, coordinate, arm, blocks):
    pair = slot["arm_descriptor"]
    policy = plan["settings"]["contrast"][arm]
    build = {key: pair["build"][key] for key in ("revision", "tree")} | pair["arms"][
        arm
    ]
    arm_plan = dict(
        format="successor-smt-arm-plan-v1",
        phase=phase,
        cell=list(KEY),
        slot_id=slot["id"],
        coordinate=coordinate,
        order=slot["order"],
        arm=arm,
        policy=policy,
        build=build,
        geometry=pair["geometry"],
        blocks=[
            {"controls": block["controls"] | {"policy": policy}}
            for block in pair["blocks"]
        ],
    )
    head = dict(
        format="successor-smt-arm-envelope-v1",
        descriptor=dict(
            format="successor-smt-arm-capture-v1",
            plan_sha256=request.sha(request.canonical(arm_plan)),
            binary_sha256=build["binary_sha256"],
            blocks=[
                dict(ordinal=i, sha256=request.sha(block))
                for i, block in enumerate(blocks)
            ],
        ),
        block_sizes=list(map(len, blocks)),
    )
    return request.canonical(head) + b"\n" + b"".join(blocks)


class SMTScoreTests(unittest.TestCase):
    def validate(self, plan, cell, phase, *, synthetic=False):
        blob = request.canonical(plan)
        pin = request.sha(blob)
        return scoring.validate_score_plan(
            score,
            blob,
            pin,
            cell | {"score_plan_sha256": pin},
            phase,
            KEY,
            BUILD,
            synthetic_test=synthetic,
        )

    def test_exact_phase_and_ordered_work_binding(self):
        for phase in ("calibration", "held-out"):
            plan, cell, _ = inputs(phase, blocks_per_arm=2)
            self.assertEqual(self.validate(plan, cell, phase), plan)
            with self.assertRaises(ValueError):
                self.validate(plan, cell, phase, synthetic=True)
            descriptor = plan["primary"][0]["arm_descriptor"]
            descriptor["blocks"].reverse()
            plan["primary"][0]["ledger_sha256"] = request.sha(
                request.canonical(descriptor)
            )
            with self.assertRaisesRegex(ValueError, "binding"):
                self.validate(plan, cell, phase)
        plan, cell, _ = inputs("held-out")
        plan["reserve"].reverse()
        with self.assertRaises(ValueError):
            self.validate(plan, cell, "held-out")

    def replay(
        self,
        *,
        phase="calibration",
        hard=False,
        missing=False,
        wrong_role=False,
        swapped=False,
        replace=False,
        resources=False,
        exact_resources=False,
        lost_resources=False,
        wrong_resource_pin=False,
        high_retention=False,
        wrong_envelope_pin=False,
        budgeted=False,
    ):
        plan, cell, templates = inputs(
            phase, blocks_per_arm=2, progress=1 if hard else 100_000
        )
        if resources:
            plan["settings"]["resource_mode"] = smt_resources.MODE
            cell["controls"]["resource_mode"] = smt_resources.MODE
            for slot in plan["primary"] + plan["reserve"]:
                slot["arm_descriptor"]["controls"]["resource_mode"] = smt_resources.MODE
                slot["ledger_sha256"] = request.sha(
                    request.canonical(slot["arm_descriptor"])
                )
        plan_bytes = request.canonical(plan)
        plan_pin = request.sha(plan_bytes)
        cell["score_plan_sha256"] = plan_pin
        receipts = dict(
            format="paired-score-receipts-v1", plan_sha256=plan_pin, pairs={}
        )
        attempts, pins, resource_map = [], {}, {}
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        root = Path(directory.name)
        for i, slot in enumerate(plan["primary"] + plan["reserve"]):
            sources = {"order": slot["order"]}
            order = (
                smt_score.ARMS
                if slot["order"] == "fixed-first"
                else smt_score.ARMS[::-1]
            )
            for j, arm in enumerate(order):
                pin = None
                if (i < len(plan["primary"]) or (replace and i == 16)) and not (
                    missing and (i, arm) == (0, "fixed")
                ):
                    coordinate = 1 - j if swapped and i == 0 else j
                    block_contents = [
                        trace(
                            templates[arm][0],
                            block["controls"],
                            1 + (4 * i + 2 * coordinate + k) * 3 * 10**9,
                            submitted=not (replace and i == 0 and arm == "fixed"),
                            resources=resources,
                        )
                        for k, block in enumerate(slot["arm_descriptor"]["blocks"])
                    ]
                    if exact_resources:
                        resource_map[slot["id"], arm] = [
                            external_resources(
                                block,
                                lost=lost_resources
                                and i == 0
                                and arm == "fixed"
                                and k == 1,
                                wrong_pin=wrong_resource_pin
                                and i == 0
                                and arm == "fixed"
                                and k == 0,
                                high_retention=high_retention
                                and i == 0
                                and arm == "fixed"
                                and k == 0,
                            )
                            for k, block in enumerate(block_contents)
                        ]
                    blob = envelope(plan, phase, slot, i, arm, block_contents)
                    name = f"{slot['id']}-{arm}.smt"
                    (root / name).write_bytes(blob)
                    pin = (
                        "9" * 64
                        if wrong_envelope_pin and (i, arm) == (0, "fixed")
                        else request.sha(blob)
                    )
                    sources[arm] = {"path": name, "sha256": pin}
                pins[slot["id"], arm] = pin
            if len(sources) > 1:
                receipts["pairs"][slot["id"]] = sources
            attempts.append(
                dict(
                    slot_id=slot["id"],
                    order=slot["order"],
                    descriptor_sha256=slot["ledger_sha256"],
                    **{
                        f"{arm}_sha256": pins[slot["id"], arm] for arm in smt_score.ARMS
                    },
                )
            )
        scope = dict(
            host_id="host",
            boot_id="boot",
            cgroup_id="cgroup",
            cpus=[0, 1, 8, 9],
            memory_max_bytes=10000,
            memory_swap_max_bytes=0,
            scratch_max_bytes=10000,
            network="none",
        )
        artifacts = dict(
            revision=BUILD["revision"],
            tree=BUILD["tree"],
            binaries={arm: desc["binary_sha256"] for arm, desc in ARMS.items()},
            dependencies={"dependency": "9" * 64},
        )
        evidence = dict(
            format="release-evidence-v3",
            family=KEY[0],
            case=KEY[1],
            load=KEY[2],
            phase=phase,
            score_plan_sha256=plan_pin,
            receipts_sha256=request.sha(request.canonical(receipts)),
            qualification_sha256=cell.get("qualification_sha256"),
            build_receipt_sha256=BUILD_RECEIPT,
            manifest_sha256=MANIFEST,
            artifact_scope=artifacts,
            capture_scope=scope,
            attempts=attempts,
        )
        entries = []
        for kind, blob in (
            ("score-plan", plan_bytes),
            ("receipts", request.canonical(receipts)),
            ("evidence", request.canonical(evidence)),
        ):
            path = kind + ".json"
            (root / path).write_bytes(blob)
            entries.append(
                dict(
                    role=role_resolution.cell_role(kind, *KEY),
                    path=path,
                    sha256=request.sha(blob),
                )
            )
        fd = os.open(root, os.O_DIRECTORY)
        self.addCleanup(os.close, fd)
        resolver = role_resolution.RoleResolver(
            fd,
            request.canonical(dict(format="release-inputs-v3", objects=entries)),
            max_map_bytes=4000,
            max_file_bytes=1_000_000,
            max_total_bytes=4_000_000,
        )
        result = resolver.replay_cell(
            scorer=score,
            descriptor_bytes=request.canonical(evidence),
            descriptor_sha256=request.sha(request.canonical(evidence)),
            cell=cell,
            phase=phase,
            expected_cell=KEY,
            manifest_sha256=MANIFEST,
            build_receipt_sha256=BUILD_RECEIPT,
            build=BUILD,
            artifact_scope=artifacts,
            capture_scope=scope,
            arm_binary_roles={
                "fixed": "candidate" if wrong_role else "fixed",
                "candidate": "candidate",
            },
            capture_pins=pins,
            max_capture_bytes=40_000,
            max_total_bytes=1_000_000,
            resource_observations=resource_map if exact_resources else None,
            budgeted=budgeted,
        )
        return plan, result

    def test_role_replay_compares_cutoff_populations_without_resource_claims(self):
        plan, report = self.replay()
        self.assertEqual(report["status"], "inconclusive")
        self.assertFalse(report["authorizes_run"])
        self.assertEqual(report["comparisons"]["ts"]["goodput"]["status"], "pass")
        self.assertEqual(report["comparisons"]["ts"]["p99"]["observed_pairs"], 0)
        self.assertEqual(
            report["comparisons"]["@run"]["peak_retained_bytes"]["observed_pairs"], 0
        )
        audit = metric_registry.audit_cell_populations(score, plan, report)
        self.assertFalse(audit["population_complete"])
        self.assertTrue(audit["problems"])

    def test_missing_arm_and_no_read_on_binary_mismatch(self):
        _, report = self.replay(missing=True)
        self.assertEqual(report["primary"][0]["status"], "missing")
        self.assertEqual(report["comparisons"]["ts"]["goodput"]["observed_pairs"], 5)
        with patch.object(
            scoring, "_consume_capture", wraps=scoring._consume_capture
        ) as reader:
            with self.assertRaisesRegex(ValueError, "binary role"):
                self.replay(wrong_role=True)
            self.assertFalse(
                any(call.args[1].endswith(".smt") for call in reader.call_args_list)
            )

    def test_late_envelope_pin_failure_prevents_paired_comparisons(self):
        with patch.object(smt_score, "_compare", wraps=smt_score._compare) as compare:
            with self.assertRaisesRegex(ValueError, "capture digest mismatch"):
                self.replay(wrong_envelope_pin=True)
            compare.assert_not_called()

    def test_swapped_arms_and_matched_hard_failure(self):
        with self.assertRaisesRegex(ValueError, "planned arm order"):
            self.replay(swapped=True)
        plan, report = self.replay(hard=True)
        self.assertEqual(report["status"], "fail")
        audit = metric_registry.audit_cell_populations(score, plan, report)
        self.assertEqual(audit["hard_failures"], report["hard_failures"])

    def test_matrix_requires_independent_smt_block_lifetimes_and_exact_reports(self):
        plan, report = self.replay(hard=True)
        pair = report["primary"][0]
        descriptor = pair["arm_descriptor"]
        blocks = [
            request.sha(request.canonical(smt_arm._project(descriptor, block)))
            for block in descriptor["blocks"]
        ]
        observations = {
            arm: [
                dict(
                    host_id="host",
                    boot_id="boot",
                    process_id=f"{arm}-{i}",
                    start_ns=start,
                    end_ns=end,
                )
                for i, (start, end) in enumerate(value["block_boundaries_ns"])
            ]
            for arm, value in pair["arms"].items()
        }
        args = (
            [(KEY, pair["id"], pair, blocks, observations)],
            [(KEY, pair["id"], "primary")],
            set(),
        )
        self.assertEqual(scoring.check_matrix_independence(*args), [])
        observations["fixed"][0]["end_ns"] -= 1
        self.assertIn(
            "lifetimes do not cover SMT block boundaries",
            " ".join(scoring.check_matrix_independence(*args)),
        )
        self.assertFalse(
            metric_registry.audit_cell_populations(score, plan, report)[
                "population_complete"
            ]
        )

        import json

        outcome = {KEY: {"status": "fail", "reasons": ["matched native hard failure"]}}
        index_pin = "d" * 64

        def validate(submitted, status="fail"):
            blob = json.dumps(submitted, default=float).encode()
            pin = request.sha(blob)
            matrix = request.canonical(
                dict(
                    format="release-score-v3",
                    manifest_sha256=MANIFEST,
                    evidence_index_sha256=index_pin,
                    status=status,
                    cells=[
                        dict(
                            family=KEY[0],
                            case=KEY[1],
                            load=KEY[2],
                            report_sha256=pin,
                            **outcome[KEY],
                        )
                    ],
                )
            )
            return scoring.validate_report_bindings(
                matrix,
                request.sha(matrix),
                MANIFEST,
                index_pin,
                [KEY],
                {KEY: (pin, blob)},
                {KEY: report},
                outcome,
            )

        self.assertEqual(validate(report)["status"], "fail")
        with self.assertRaisesRegex(ValueError, "differs from frozen replay"):
            validate(report | {"status": "pass"})
        outcome[KEY]["status"] = "inconclusive"
        with self.assertRaisesRegex(ValueError, "requires fail status"):
            validate(report, "inconclusive")

    def test_resource_replay_uses_only_full_audited_populations(self):
        plan, report = self.replay(resources=True, exact_resources=True)
        arm = report["primary"][0]["arms"]["fixed"]
        self.assertEqual(
            arm["resources"]["@run"],
            {
                "cpu_ns": 1000,
                "incremental_peak_rss_bytes": 8192,
                "peak_retained_bytes": 3072,
            },
        )
        self.assertEqual(arm["resources"]["ts"], {})
        self.assertEqual(
            arm["metrics"]["@run"]["cpu_seconds_per_on_time"],
            score.Fraction(1, 2_000_000),
        )
        for metric in score.COSTS:
            self.assertEqual(report["comparisons"]["@run"][metric]["status"], "pass")
        issues = metric_registry.audit_cell_populations(score, plan, report)["problems"]
        self.assertTrue(all("/@run/" not in issue["reason"] for issue in issues))
        self.assertEqual(report["status"], "inconclusive")
        self.assertFalse(report["authorizes_run"])

        plan, report = self.replay(
            resources=True, exact_resources=True, lost_resources=True
        )
        arm = report["primary"][0]["arms"]["fixed"]
        self.assertEqual(
            arm["resource_observation_blocks"]["@run"]["incremental_peak_rss_bytes"], 1
        )
        self.assertIsNone(arm["metrics"]["@run"]["incremental_peak_rss_bytes"])
        self.assertEqual(
            report["comparisons"]["@run"]["incremental_peak_rss_bytes"][
                "observed_pairs"
            ],
            5,
        )
        issues = metric_registry.audit_cell_populations(score, plan, report)["problems"]
        self.assertTrue(
            any(
                "run/@run/incremental-peak-rss-bytes" in issue["reason"]
                for issue in issues
            )
        )

    def test_diagnostic_memory_and_foreign_resource_pin(self):
        _, report = self.replay(resources=True)
        arm = report["primary"][0]["arms"]["fixed"]
        self.assertEqual(arm["resources"]["@run"], {"cpu_ns": 1000})
        self.assertEqual(
            arm["block_resources"][0]["boundary"]["diagnostics"][1]["rss_sample_bytes"],
            40,
        )
        self.assertIsNone(arm["metrics"]["@run"]["peak_retained_bytes"])
        self.assertIsNone(arm["metrics"]["@run"]["incremental_peak_rss_bytes"])
        with self.assertRaisesRegex(
            ValueError, "resource observation binding mismatch"
        ):
            self.replay(resources=True, exact_resources=True, wrong_resource_pin=True)

    def test_budgeted_smt_replay_omits_legacy_ranks(self):
        plan, report = self.replay(resources=True, exact_resources=True, budgeted=True)
        self.assertEqual(report["tail_floors"], {"p99": 10_000})
        timing = report["primary"][0]["arms"]["fixed"]["audit"]["classes"]["ts"][
            "exact_timing"
        ]["offer_to_completion_ns"]
        self.assertNotIn("p99.99", timing)
        self.assertNotIn("p99.999", timing)
        audit = metric_registry.audit_cell_populations(
            score, plan, report, budgeted=True
        )
        self.assertTrue(audit["problems"])
        self.assertTrue(
            all("/p99-" not in item["reason"] for item in audit["problems"])
        )

    def test_retention_capacity_veto_survives_partial_resource_coverage(self):
        plan, report = self.replay(
            resources=True,
            exact_resources=True,
            lost_resources=True,
            high_retention=True,
        )
        self.assertEqual(report["status"], "fail")
        hard = [
            {
                "pair": "s0",
                "arm": "fixed",
                "reason": "retention exceeded the SMT memory bound",
            }
        ]
        self.assertEqual(report["hard_failures"], hard)
        audit = metric_registry.audit_cell_populations(score, plan, report)
        self.assertEqual(audit["hard_failures"], hard)
        self.assertFalse(audit["population_complete"])

    def test_reserve_replaces_only_quality_invalid_same_order(self):
        _, report = self.replay(phase="held-out", replace=True)
        self.assertEqual(report["primary"][0]["status"], "invalid")
        self.assertEqual(report["reserve"][0]["replaces"], "s0")
        self.assertEqual(report["selected"][0], "s16")
        self.assertEqual(report["reserve"][1]["status"], "missing")


if __name__ == "__main__":
    unittest.main()
