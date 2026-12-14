import json
import hashlib
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from copy import deepcopy
from unittest.mock import patch


BINARY = os.environ.get("SCHED_FLOW_LIFECYCLE_BINARY")

sys.path.insert(0, str(Path(__file__).resolve().parent / "cpu-workloads"))
from lifecycle_trace import describe, stages
from lifecycle_pair import batch_contract, evaluate, validate_batch, validate_design


class LifecycleTraceTest(unittest.TestCase):
    def test_missing_final_segment_excludes_flow_end_and_counts_absence(self):
        ledger = {
            "workload": "chase",
            "hops": 16,
            "offers": [{"id": 0, "kind": "ves", "offer_ns": 0}],
        }
        capture = {
            "lost_records": 4,
            "events": [
                {
                    "id": 0,
                    "status": "completed",
                    "end_ns": 5,
                    "terminal_ns": 10,
                    "segments": [{"start_ns": 3, "end_ns": 5}],
                }
            ],
        }
        with patch(
            "lifecycle_trace.reconcile", return_value={"capture_gate_pass": False}
        ):
            report = stages(ledger, capture)["by_class"]["ves"]
        end = report["flow_intervals"]["execution_end_to_terminal"]
        execution = report["segment_intervals"]["execution"]
        self.assertEqual((end["status"], end["missing"]), ("unavailable", 1))
        self.assertEqual((execution["status"], execution["missing"]), ("partial", 1))

    def test_missing_stage_endpoint_does_not_fabricate_zero(self):
        complete = {"start": 10, "end": 10}
        incomplete = {"start": 20}
        result = describe([complete, incomplete], "start", "end")
        self.assertEqual(result["status"], "partial")
        self.assertEqual(result["median"], 0)
        self.assertEqual(result["samples"], 1)
        self.assertEqual(result["missing"], 1)
        missing = describe([incomplete], "start", "end")
        self.assertEqual(missing["status"], "unavailable")
        self.assertNotIn("median", missing)

    def test_paired_design_keeps_matched_paths_and_disjoint_seeds(self):
        design = {
            "schema_version": 2,
            "completion_contract_version": 2,
            "batch_boundary": "caller-done",
            "pacing": "sequential-caller",
            "workload": "affine-f32",
            "fixed": "affine-ts",
            "candidate": "affine-ves",
            "count": 32,
            "target_ns": 10_000,
            "repetitions": 12,
            "qualification_seed": 29,
        }
        self.assertEqual(validate_design(design)[1], "affine-direct")
        flow_scope = {
            "batch_boundary": "runtime-tail-confirmed",
            "pacing": "depth-one-notification",
        }
        self.assertEqual(
            validate_design(
                design
                | flow_scope
                | {"fixed": "flow-ves", "candidate": "flow-ves-sender"}
            )[1],
            "affine-direct",
        )
        self.assertEqual(
            validate_design(
                design
                | flow_scope
                | {
                    "workload": "scalar-recurrence",
                    "fixed": "flow-ts",
                    "candidate": "flow-ts-sender",
                }
            )[1],
            "direct",
        )
        for bad in (
            {"candidate": "inline"},
            {"candidate": "flow-ts-sender"},
            {"qualification_seed": 0},
            {"repetitions": 8},
            {"schema_version": 1},
            {"completion_contract_version": 1},
            flow_scope,
        ):
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                validate_design(design | bad)

    def test_cpu_cost_gate_and_efficiency_use_same_batch_scope(self):
        pair = {
            "fixed": {
                "completed_operations": 100,
                "batch_boundary": "runtime-tail-confirmed",
                "process_cpu_ns": 200,
                "wall_ns": 900,
                "complete_process_cpu_ns": 400,
                "complete_wall_ns": 1000,
            },
            "candidate": {
                "completed_operations": 100,
                "batch_boundary": "runtime-tail-confirmed",
                "process_cpu_ns": 200,
                "wall_ns": 900,
                "complete_process_cpu_ns": 800,
                "complete_wall_ns": 1000,
            },
            "reference": {
                "batch_boundary": "caller-done",
                "completed_operations": 100,
                "process_cpu_ns": 200,
                "wall_ns": 800,
            },
        }
        report = evaluate([pair] * 8)
        self.assertEqual(report["status"], "FAIL")
        self.assertEqual(
            report["comparisons"]["completion_throughput"]["status"], "pass"
        )
        self.assertEqual(
            report["scheduling_efficiency_proxy_by_pair"][0],
            {"fixed": 0.5, "candidate": 0.25},
        )

    def flow_receipt(self, mode):
        path = "flow-ts-sender"
        design = {"workload": "scalar-recurrence", "count": 2}
        receipt = {
            "schema_version": 2,
            "mode": mode,
            "path": path,
            "workload": design["workload"],
            "completed_operations": 2,
            "stopped_operations": 0,
            "iterations": 7,
            "seed": 29,
            "checksum": 5,
            "busy_retries": 1,
            "full_retries": 0,
            "offered": 3,
            "accepted": 2,
            "delivered": 2,
            "confirmed_runtime_tails": 2,
            "runtime_generation": 1,
            "wall_ns": 36,
            "process_cpu_ns": 24,
            "complete_wall_ns": 38,
            "complete_process_cpu_ns": 26,
            "shutdown_ns": 2,
        } | batch_contract(path, mode)
        if mode == "diagnostic":
            receipt.update(
                trace_losses=[0, 0, 0],
                endpoint_losses=0,
                fence_observed=38,
                flow_trace_ns=[[1, 1], [1, 1]],
                caller_endpoints=[],
                runtime_endpoints=[],
            )
            for offer, base in ((1, 0), (3, 21)):
                identity = {"generation": 1, "offer_id": offer}
                receipt["caller_endpoints"].append(
                    identity
                    | {
                        "offer_begin": base,
                        "api_return": base + 10,
                        "consumer_enter": base + 5,
                        "result_published": base + 6,
                        "caller_done": base + 12,
                    }
                )
                receipt["runtime_endpoints"].append(
                    identity
                    | {
                        "handoff": base + 1,
                        "report_capture_begin": base + 1,
                        "report_capture_end": base + 2,
                        "slot_released": base + 3,
                        "delivery_enter": base + 4,
                        "delivery_return": base + 8,
                        "runtime_tail_complete": base + 15,
                    }
                )
        return receipt, path, design

    def test_batch_scope_mismatch_or_tail_count_is_rejected(self):
        row, path, design = self.flow_receipt("measurement")
        validate_batch(row, path, design, 7, 29)
        for bad in (
            {"schema_version": 1},
            {"completion_contract_version": 1},
            {"batch_boundary": "caller-done"},
            {"mode": "diagnostic"},
            {"pacing": "sequential-caller"},
            {"instrumentation": "none"},
            {"confirmed_runtime_tails": 1},
            {"confirmed_runtime_tails": 3},
            {"confirmed_runtime_tails": None},
            {"complete_wall_ns": 35},
            {"complete_process_cpu_ns": 23},
            {"caller_endpoints": []},
        ):
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                validate_batch(row | bad, path, design, 7, 29)

    def test_diagnostic_phase_order_identity_and_presence(self):
        row, path, design = self.flow_receipt("diagnostic")

        def validate(receipt):
            return validate_batch(receipt, path, design, 7, 29, mode="diagnostic")

        phases = validate(row)
        self.assertEqual(phases["median_ns"]["report_capture_ns"], 1)
        self.assertEqual(phases["median_ns"]["delivery_call_ns"], 4)
        self.assertEqual(phases["fence_after_batch_endpoints_ns"], 2)
        cpu_loss = {"trace_losses": [0, 0, 1], "flow_trace_ns": [None, None]}
        self.assertEqual(validate(row | cpu_loss)["legacy_flow_trace"], "UNAVAILABLE")
        with self.assertRaises(ValueError):
            validate_batch(row, path, design, 7, 29)
        for key, bad in (
            ("trace_losses", [0, 1, 0]),
            ("trace_losses", [0, 0, 1]),
            ("endpoint_losses", 1),
            ("fence_observed", 30),
            ("flow_trace_ns", [None, None]),
        ):
            with self.subTest(key=key), self.assertRaises(ValueError):
                validate(row | {key: bad})
        for key, bad in (
            ("offer_id", 1),  # duplicate
            ("offer_id", 2),  # unknown despite being within offered count
            ("generation", 2),
            ("delivery_return", None),
            ("delivery_return", 12),
            ("runtime_tail_complete", None),
        ):
            malformed = deepcopy(row)
            malformed["runtime_endpoints"][1][key] = bad
            with self.subTest(key=key, bad=bad), self.assertRaises(ValueError):
                validate(malformed)
        malformed = deepcopy(row)
        del malformed["runtime_endpoints"][1]["runtime_tail_complete"]
        with self.assertRaises(ValueError):
            validate(malformed)


@unittest.skipUnless(BINARY, "set SCHED_FLOW_LIFECYCLE_BINARY to run native checks")
class LifecycleTest(unittest.TestCase):
    def test_diagnostic_preserves_qualification_without_scoring(self):
        runner = Path(__file__).resolve().parent / "cpu-workloads/lifecycle_pair.py"
        binary = Path(BINARY).resolve()
        with tempfile.TemporaryDirectory() as work:
            root = Path(work)
            wrapper = root / "counter"
            wrapper.write_text(
                f"#!{sys.executable}\n"
                "import os, sys\n"
                "from pathlib import Path\n"
                "Path(sys.argv[2]).write_text('{}')\n"
                "os.execv(sys.argv[4], sys.argv[4:])\n"
            )
            wrapper.chmod(0o700)
            design = root / "design.json"
            design.write_text(
                json.dumps(
                    {
                        "schema_version": 2,
                        "completion_contract_version": 2,
                        "batch_boundary": "caller-done",
                        "pacing": "sequential-caller",
                        "binary_sha256": hashlib.sha256(
                            binary.read_bytes()
                        ).hexdigest(),
                        "workload": "scalar-recurrence",
                        "fixed": "inline",
                        "candidate": "caller",
                        "count": 8,
                        "target_ns": 0,
                        "repetitions": 6,
                        "qualification_seed": 1,
                    }
                )
            )
            out = root / "evidence"
            completed = subprocess.run(
                [
                    sys.executable,
                    "-B",
                    str(runner),
                    str(design),
                    str(binary),
                    "--design-sha256",
                    hashlib.sha256(design.read_bytes()).hexdigest(),
                    "--mode",
                    "diagnostic",
                    "--profiler",
                    str(wrapper),
                    "--profiler-sha256",
                    hashlib.sha256(wrapper.read_bytes()).hexdigest(),
                    "--out",
                    str(out),
                    "--lock",
                    str(root / "lock"),
                ],
                capture_output=True,
                text=True,
                timeout=20,
            )
            evidence = json.loads((out / "evidence.json").read_text())
            self.assertEqual(completed.returncode, 2, completed.stderr)
            self.assertEqual(evidence["qualification"]["status"], "PASS")
            self.assertEqual(evidence["statistical_evaluation"]["status"], "NOT_RUN")
            self.assertEqual(evidence["status"], "INVALID")
            self.assertEqual(
                evidence["captures"][-1]["hardware_counters"]["status"], "invalid"
            )

    def invoke(self, *args):
        return subprocess.run(
            [str(Path(BINARY).resolve()), *map(str, args)],
            capture_output=True,
            text=True,
            timeout=10,
        )

    def read(self, *args):
        completed = self.invoke(*args)
        self.assertEqual(completed.returncode, 0, completed.stderr)
        return json.loads(completed.stdout)

    def test_paths_execute_the_same_useful_work(self):
        for iterations in (0, 7):
            checksums = []
            for path in (
                "direct",
                "inline",
                "caller",
                "cross-thread",
                "dependency-chain",
                "fan-in",
                "bulk",
            ):
                with self.subTest(path=path, iterations=iterations):
                    row = self.read(path, 64, iterations, "--seed", 29)
                    self.assertEqual(row["completed_operations"], 64)
                    self.assertEqual(row["iterations"], iterations)
                    self.assertEqual(row["seed"], 29)
                    self.assertGreater(row["wall_ns"], 0)
                    checksums.append(row["checksum"])
            self.assertEqual(len(set(checksums)), 1)
        self.assertEqual(self.read("direct", 64, 0)["checksum"], sum(range(1, 65)))

    def test_queued_stop_is_not_counted_as_useful_work(self):
        row = self.read("cancel-queued", 64, 0)
        self.assertEqual(row["completed_operations"], 0)
        self.assertEqual(row["stopped_operations"], 64)
        self.assertNotEqual(self.invoke("cancel-queued", 64, 1).returncode, 0)

    def test_managed_scheduler_paths_preserve_useful_work(self):
        baseline = self.read("direct", 64, 7)["checksum"]
        for path in ("managed-ts", "managed-ves", "flow-ts", "flow-ts-sender"):
            with self.subTest(path=path):
                result = self.invoke(path, 64, 7)
                if result.returncode == 77:
                    self.skipTest(result.stderr)
                self.assertEqual(result.returncode, 0, result.stderr)
                row = json.loads(result.stdout)
                self.assertEqual(row["checksum"], baseline)
                self.assertEqual(row["completed_operations"], 64)
                self.assertGreaterEqual(row["busy_retries"], 0)
                if path.startswith("flow-"):
                    self.assert_flow_counts(row, 64)

    def test_registered_affine_paths_match_exact_tail(self):
        baseline = self.read("affine-direct", 32, 4105)["checksum"]
        for path in ("affine-ts", "affine-ves", "flow-ves", "flow-ves-sender"):
            with self.subTest(path=path):
                result = self.invoke(path, 32, 4105)
                if result.returncode == 77:
                    self.skipTest(result.stderr)
                self.assertEqual(result.returncode, 0, result.stderr)
                row = json.loads(result.stdout)
                self.assertEqual(row["workload"], "affine-f32")
                self.assertEqual(row["completed_operations"], 32)
                self.assertEqual(row["checksum"], baseline)
                if path.startswith("flow-"):
                    self.assert_flow_counts(row, 32)

    def assert_flow_counts(self, row, count):
        self.assertEqual(row["accepted"], count)
        self.assertEqual(row["delivered"], count)
        self.assertEqual(row["confirmed_runtime_tails"], count)
        self.assertGreaterEqual(row["complete_wall_ns"], row["wall_ns"])
        self.assertGreaterEqual(row["complete_process_cpu_ns"], row["process_cpu_ns"])
        self.assertEqual(
            row["offered"], count + row["busy_retries"] + row["full_retries"]
        )

    def test_seeded_managed_diagnostics_are_separate(self):
        for count in (1, 4):
            for path in ("flow-ts", "flow-ts-sender"):
                with self.subTest(path=path, count=count):
                    completed = self.invoke(path, count, 7, "--trace", "--seed", 29)
                    if completed.returncode == 77:
                        self.skipTest(completed.stderr)
                    self.assertEqual(completed.returncode, 0, completed.stderr)
                    row = json.loads(completed.stdout)
                    phases = validate_batch(
                        row,
                        path,
                        {"workload": "scalar-recurrence", "count": count},
                        7,
                        29,
                        mode="diagnostic",
                    )
                    self.assertEqual(phases["samples"], count)
                    self.assertEqual(
                        row["checksum"],
                        self.read("direct", count, 7, "--seed", 29)["checksum"],
                    )

    def test_affine_calibration_reports_distinct_workload_geometry(self):
        row = self.read("calibrate-affine", 1000)
        self.assertEqual(row["mode"], "calibration")
        self.assertEqual(row["workload"], "affine-f32")
        self.assertGreater(row["iterations"], 0)

    def test_calibration_stays_distinct_from_measurement(self):
        for target in (0, 100, 1_000, 10_000, 100_000, 1_000_000):
            with self.subTest(target=target):
                row = self.read("calibrate", target)
                self.assertEqual(row["mode"], "calibration")
                self.assertEqual(row["target_ns"], target)
                self.assertEqual(row["iterations"] == 0, target == 0)
                self.assertGreater(row["sample_count"], 0)

    def test_invalid_geometry_fails(self):
        for args in (("bad", 10, 0), ("inline", 0, 0), ("calibrate", 1_000_001)):
            with self.subTest(args=args):
                self.assertNotEqual(self.invoke(*args).returncode, 0)
