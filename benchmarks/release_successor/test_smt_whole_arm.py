import tempfile
import unittest
from unittest.mock import patch

import request
import smt_payload
import smt_whole_arm
import smt_resources
from test_plan_binding import score
import captures
from test_smt_arm import data
from test_smt_block import raw
from test_smt_resources import witness


class SMTWholeArmTests(unittest.TestCase):
    def setUp(self):
        source, _, _, _, captures_by_slot, _ = data()
        block = source["slots"][0]["blocks"][0]
        self.controls = block["controls"]
        self.original = captures_by_slot[0]["arms"]["fixed"][0]
        self.build = dict(revision="1" * 40, tree="2" * 40, binary_sha256="3" * 64)
        geometry = dict(source["geometry"], blocks=2)
        self.plan = dict(
            format="successor-smt-arm-plan-v1",
            phase="calibration",
            cell=source["cell"],
            slot_id="first",
            coordinate=0,
            order="fixed-first",
            arm="fixed",
            policy="fixed1",
            build=self.build,
            geometry=geometry,
            blocks=[block, block],
        )
        self.traces = [self.trace(0), self.trace(3_000_000_000, extra_latency=10)]
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.inputs = dict(
            expected_build=dict(self.build),
            geometry_limits=dict(
                blocks=2,
                offers=2,
                duration_ns=4_000_000_004,
                file_bytes=20000,
                record_bytes=20000,
                memory_bytes=10000,
                scratch_bytes=10000,
            ),
            budgets=dict(
                bytes=20000,
                records=100,
                samples=2,
                scratch_bytes=16,
                working_bytes=1024**2,
            ),
            scratch_dir=directory.name,
            scorer=score,
            accounting=captures,
        )

    def trace(self, shift, *, extra_latency=0, measure_completion=True):
        rows = [request.parse(line) for line in self.original.splitlines()]
        trial, _, task, drop = rows
        if measure_completion:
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
                task[name] += 1_000_000_000
            task["retired_ns"] += extra_latency
            task["offer"] = 2
            witness = smt_payload.payload(self.controls, 0, 2)
            task.update(
                payload_input=witness["input"], payload_output=witness["output"]
            )
            drop.update(offer=1, scheduled_ns=trial["origin_ns"])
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
        return raw(rows)

    def descriptor(self):
        return dict(
            format="successor-smt-arm-capture-v1",
            plan_sha256=request.sha(request.canonical(self.plan)),
            binary_sha256=self.build["binary_sha256"],
            blocks=[
                dict(ordinal=i, sha256=request.sha(trace))
                for i, trace in enumerate(self.traces)
            ],
        )

    def inspect(
        self, *, descriptor=None, traces=None, plan_pin=None, descriptor_pin=None
    ):
        plan = request.canonical(self.plan)
        descriptor = request.canonical(
            descriptor if descriptor is not None else self.descriptor()
        )
        return smt_whole_arm.inspect(
            plan,
            plan_pin or request.sha(plan),
            descriptor,
            descriptor_pin or request.sha(descriptor),
            traces if traces is not None else self.traces,
            **self.inputs,
        )

    def test_orders_two_blocks_and_pools_raw_completion_ranks(self):
        report = self.inspect()
        self.assertEqual(report["status"], "diagnostic")
        self.assertFalse(report["authorizes_run"])
        self.assertFalse(report["population_complete"])
        self.assertEqual(report["blocks"], 2)
        self.assertEqual(report["duration_ns"], 3999999998)
        self.assertEqual(report["verified_payloads"], 2)
        ts = report["classes"]["ts"]
        self.assertEqual((ts["offered"], ts["completed"], ts["on_time"]), (2, 2, 2))
        ranks = ts["exact_timing"]["offer_to_completion_ns"]
        self.assertEqual((ranks["n"], ranks["p50"], ranks["p95"]), (2, 18, 28))
        self.assertIsNone(ranks["p99"])
        self.assertIn(
            "unavailable observation: run/@run/peak-retained-bytes",
            report["observation_problems"],
        )

    def test_boundaries_and_prepublication_losses_are_preserved(self):
        self.traces[1] = self.trace(3_000_000_000, measure_completion=False)
        report = self.inspect()
        ts = report["classes"]["ts"]
        self.assertEqual(
            (ts["offered"], ts["completed"], ts["never_submitted"]), (2, 1, 1)
        )
        self.assertEqual(ts["deadline_failures"], 1)
        self.assertEqual(
            report["capture_quality_problems"], ["ts: offers never submitted"]
        )

    def test_rejects_bad_descriptor_or_build_and_reordered_captures(self):
        with self.assertRaisesRegex(ValueError, "plan pin"):
            self.inspect(plan_pin="0" * 64)
        with self.assertRaisesRegex(ValueError, "descriptor pin"):
            self.inspect(descriptor_pin="0" * 64)
        descriptor = self.descriptor()
        with self.assertRaisesRegex(ValueError, "descriptor binding"):
            self.inspect(descriptor=dict(descriptor, binary_sha256="f" * 64))
        with self.assertRaisesRegex(ValueError, "block coverage"):
            self.inspect(traces=self.traces[:1])
        with self.assertRaisesRegex(ValueError, "block pin"):
            self.inspect(traces=list(reversed(self.traces)))
        with self.assertRaisesRegex(ValueError, "block order"):
            self.inspect(descriptor=dict(descriptor, blocks=descriptor["blocks"][::-1]))
        self.inputs["expected_build"]["binary_sha256"] = "0" * 64
        with self.assertRaisesRegex(ValueError, "build mismatch"):
            self.inspect()

    def test_stream_reads_next_block_after_auditing_previous_block(self):
        traces = self.traces

        with patch.object(
            smt_whole_arm.smt_block,
            "verified_block",
            wraps=smt_whole_arm.smt_block.verified_block,
        ) as verified:

            class Stream:
                def __len__(self):
                    return len(traces)

                def __iter__(self):
                    for i, trace in enumerate(traces):
                        if verified.call_count != i:
                            raise AssertionError("block read before prior block audit")
                        yield trace

            report = self.inspect(traces=Stream())
            self.assertEqual(report["blocks"], 2)

    def test_standalone_resource_boundaries_must_not_overlap(self):
        slack = 1_100_000_000
        self.plan["geometry"]["quiescence_ns"] = slack
        self.inputs["geometry_limits"]["duration_ns"] += 2 * slack
        self.inputs.update(resource_mode=smt_resources.MODE, resource_cpu_count=4)
        for index, trace in enumerate(self.traces):
            rows = [request.parse(line) for line in trace.splitlines()]
            trial = rows[0]
            boundaries = witness(trial["origin_ns"], trial["end_ns"])
            if index == 0:
                boundaries["after"]["timestamp_ns"] += 1_050_000_000
            trial["boundary_resources"] = boundaries
            self.traces[index] = raw(rows)
        with self.assertRaisesRegex(ValueError, "resource intervals overlap"):
            self.inspect()

    def test_rejects_overlaps_reuse_and_exhausted_budgets(self):
        self.traces[1] = self.trace(0, extra_latency=1)
        with self.assertRaisesRegex(ValueError, "intervals overlap"):
            self.inspect()
        self.traces[1] = self.traces[0]
        with self.assertRaisesRegex(ValueError, "capture reused"):
            self.inspect()
        self.traces[1] = self.trace(3_000_000_000)
        for budget, limit, reason in (
            ("bytes", 100, "combined capture budget"),
            ("records", 5, "combined capture budget"),
            ("samples", 1, "sample budget"),
            ("scratch_bytes", 8, "scratch bound exceeded"),
        ):
            with self.subTest(budget=budget):
                original = self.inputs["budgets"][budget]
                self.inputs["budgets"][budget] = limit
                with self.assertRaisesRegex(ValueError, reason):
                    self.inspect()
                self.inputs["budgets"][budget] = original
