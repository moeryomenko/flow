"""Deterministic resource-evidence controls for retained SMT block replay."""

import copy
import unittest

import request
import smt_resources
from test_smt_block import fixture, replay


def witness(origin, cutoff):
    def endpoint(timestamp, cpu, rss, retained):
        return dict(
            timestamp_ns=timestamp,
            cpu_ns=cpu,
            rss_sample_bytes=rss,
            rss_kernel_hwm_bytes=60,
            retained_root_sample_bytes=retained,
        )

    return dict(
        format=smt_resources.FORMAT,
        clock="CLOCK_MONOTONIC",
        cpu_clock="CLOCK_PROCESS_CPUTIME_ID",
        rss_kernel_hwm_reset=True,
        before=endpoint(origin - 1, 200, 30, 2),
        after=endpoint(cutoff + 1, 700, 40, 4),
    )


class BoundaryTests(unittest.TestCase):
    def test_pinned_block_reads_cpu_delta_and_keeps_diagnostic_samples(self):
        rows, controls = fixture()
        self.assertNotIn("boundary_resources", replay(rows, controls))
        trial = rows[0]
        trial["boundary_resources"] = witness(trial["origin_ns"], trial["end_ns"])
        evidence = replay(rows, controls)["boundary_resources"]
        self.assertEqual(evidence["cpu_ns"], 500)
        self.assertEqual(evidence["diagnostics"][1]["rss_kernel_hwm_bytes"], 60)
        self.assertNotIn("incremental_peak_rss_bytes", evidence)
        self.assertNotIn("peak_retained_bytes", evidence)

    def test_missing_counter_and_contradictions_are_distinct(self):
        rows, controls = fixture()
        trial = rows[0]
        trial["boundary_resources"] = witness(trial["origin_ns"], trial["end_ns"])
        trial["boundary_resources"]["before"]["cpu_ns"] = None
        self.assertIsNone(replay(rows, controls)["boundary_resources"]["cpu_ns"])
        for side, field, value in (
            ("after", "timestamp_ns", trial["end_ns"] - 1),
            ("before", "cpu_ns", 701),
            ("after", "rss_sample_bytes", True),
        ):
            with self.subTest(field=field):
                altered = copy.deepcopy(rows)
                altered[0]["boundary_resources"][side][field] = value
                with self.assertRaises((request.Invalid, ValueError)):
                    replay(altered, controls)


class ExactResourceTests(unittest.TestCase):
    def observation(self):
        return {
            "format": smt_resources.OBSERVATION_FORMAT,
            "capture_sha256": "a" * 64,
            "interval_ns": [10, 30],
            "scopes": {
                "@run": {
                    "cpu_ns": [2, 22],
                    "peak_retained_bytes": {
                        "baseline_bytes": 4,
                        "end_bytes": 9,
                        "lost_records": 0,
                        "changes": [
                            {"sequence": 0, "timestamp_ns": 10, "delta_bytes": 12},
                            {"sequence": 1, "timestamp_ns": 20, "delta_bytes": -7},
                        ],
                    },
                },
                "ts": {"cpu_ns": [1, 8]},
                "ves": {"cpu_ns": [5, 14]},
            },
        }

    def test_scoped_cpu_and_reconciled_retention(self):
        boundary = {"interval_ns": [10, 30], "cpu_ns": 20}
        scope = smt_resources.reconcile(
            boundary, self.observation(), "a" * 64, ["ts", "ves"], 2
        )
        self.assertEqual(
            scope,
            {
                "@run": {"cpu_ns": 20, "peak_retained_bytes": 16},
                "ts": {"cpu_ns": 7},
                "ves": {"cpu_ns": 9},
            },
        )
        resources, coverage = smt_resources.summarize(
            [scope, {"ts": {"cpu_ns": 1}}], ["ts", "ves"]
        )
        self.assertEqual(resources["ts"], {"cpu_ns": 8})
        self.assertEqual(coverage["@run"]["peak_retained_bytes"], 1)
        self.assertNotIn("peak_retained_bytes", resources["@run"])

    def test_rejects_relabelled_timestamps_and_conflicting_totals(self):
        boundary = {"interval_ns": [10, 30], "cpu_ns": 20}
        observation = self.observation()
        metrics = observation["scopes"]["@run"]
        ledger = metrics["peak_retained_bytes"]
        for target, key, altered, error in (
            (ledger, "end_bytes", 10, "end does not reconcile"),
            (ledger["changes"][0], "timestamp_ns", 21, "change order"),
            (ledger["changes"][0], "delta_bytes", -5, "invalid integer"),
            (metrics, "cpu_ns", [2, 21], "counter mismatch"),
            (
                observation["scopes"]["ts"],
                "cpu_ns",
                [1, 21],
                "exceed the observed scope",
            ),
        ):
            with self.subTest(key=key):
                original = target[key]
                target[key] = altered
                try:
                    with self.assertRaisesRegex(ValueError, error):
                        smt_resources.reconcile(
                            boundary, observation, "a" * 64, ["ts", "ves"], 2
                        )
                finally:
                    target[key] = original
