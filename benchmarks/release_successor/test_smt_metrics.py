import unittest

import request
import smt_metrics
import smt_payload
from test_plan_binding import score
import captures
from test_smt_block import fixture, raw


class SMTMetricTests(unittest.TestCase):
    def test_verified_block_counts_due_offers_and_keeps_unsubmitted(self):
        rows, controls = fixture()
        controls["offered_per_core_per_second"] = 2
        rows[0].update(offered_per_core_per_second=2, scalar_payload_version=1)
        rows[1]["missed"] = 1
        payload = smt_payload.payload(controls, 0, 1)
        rows[2].update(payload_input=payload["input"], payload_output=payload["output"])
        rows.append(
            {
                "type": "offer_drop",
                "core": 0,
                "class": "ts",
                "offer": 2,
                "scheduled_ns": 500_000_019,
                "decided_ns": 1_000_000_019,
                "disposition": "cutoff",
            }
        )
        data = raw(rows)
        inputs = dict(approved_policies=("fixed1",), scorer=score, accounting=captures)
        result = smt_metrics.inspect(data, request.sha(data), controls, **inputs)
        self.assertEqual(result["status"], "diagnostic")
        self.assertFalse(result["authorizes_run"])
        self.assertFalse(result["population_complete"])
        self.assertEqual(result["verified_payloads"], 1)
        self.assertEqual(
            result["capture_quality_problems"], ["ts: offers never submitted"]
        )
        ts = result["classes"]["ts"]
        for field, expected in (
            ("offered", 2),
            ("submitted", 1),
            ("never_submitted", 1),
            ("rejected", 0),
            ("due", 2),
            ("deadline_failures", 1),
            ("completed", 1),
            ("on_time", 1),
            ("unfinished", 0),
        ):
            self.assertEqual(ts[field], expected, field)
        self.assertEqual(
            ts["exact_timing"]["offer_to_completion_ns"],
            {"n": 1, "p99": None, "p99.99": None, "p99.999": None},
        )
        observations = {
            (row["requirement"]["population"], row["requirement"]["metric"]): row
            for row in result["observations"]
        }
        self.assertEqual(observations["ts", "deadline-failure"]["count"], 2)
        self.assertEqual(observations["ts", "p99"]["count"], 1)
        self.assertTrue(observations["ts", "p99"]["exact"])
        self.assertIn(
            "unavailable observation: class/ts/p99", result["observation_problems"]
        )
        self.assertFalse(observations["@run", "incremental-peak-rss-bytes"]["exact"])
        self.assertFalse(observations["ts", "cpu-seconds-per-on-time"]["exact"])
        with self.assertRaisesRegex(ValueError, "block digest mismatch"):
            smt_metrics.inspect(data, "0" * 64, controls, **inputs)
        with self.assertRaisesRegex(ValueError, "committed steps mismatch"):
            smt_metrics.inspect(
                data, request.sha(data), dict(controls, steps=26), **inputs
            )
        rows[2]["payload_output"] ^= 1
        changed = raw(rows)
        with self.assertRaisesRegex(ValueError, "scalar payload witness mismatch"):
            smt_metrics.inspect(changed, request.sha(changed), controls, **inputs)

    def test_publication_rejection_differs_from_prepublication_dispositions(self):
        row = dict(
            type="offer_drop",
            scheduled_ns=101,
            attempted_ns=102,
            decided_ns=103,
            disposition="publication_rejected",
        )
        row["class"] = "ts"
        result = smt_metrics._normalized_offer(captures, row, 100, 1_000, 20)
        metrics = captures.summarize([result], 900)
        self.assertEqual((metrics["submitted"], metrics["rejected"]), (1, 1))
        for disposition in ("backlog_rejected", "admission_timeout", "cutoff"):
            changed = dict(row, disposition=disposition, attempted_ns=0)
            result = smt_metrics._normalized_offer(captures, changed, 100, 1_000, 20)
            metrics = captures.summarize([result], 900)
            self.assertEqual((metrics["never_submitted"], metrics["rejected"]), (1, 0))
            self.assertEqual(metrics["all_offer_deadline_failures"], 1)

    def test_cutoff_excludes_timely_retirement_during_drain(self):
        task = dict(
            type="task",
            scheduled_ns=180,
            submitted_ns=182,
            accepted_ns=204,
            dispatched_ns=185,
            retired_ns=205,
        )
        task["class"] = "ves"
        offer, event = smt_metrics._normalized_offer(captures, task, 100, 200, 30)
        metrics = captures.summarize([(offer, event)], 100)
        self.assertEqual(metrics["due"], 0)
        self.assertEqual(metrics["completed"], 0)
        self.assertEqual(metrics["on_time"], 0)
        self.assertEqual(metrics["offer_to_completion_ns"]["n"], 0)
        self.assertEqual(metrics["unfinished"], 1)
        self.assertEqual(metrics["unfinished_age_ns"]["max"], 20)
        self.assertTrue(event.admission_known)
        late = dict(task, dispatched_ns=203)
        _, uncertain = smt_metrics._normalized_offer(captures, late, 100, 200, 30)
        self.assertFalse(uncertain.admission_known)
