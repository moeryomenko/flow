"""Compare verified lifecycle batches using calibrated, frozen work."""

import argparse
from fractions import Fraction
from itertools import permutations
import os
from pathlib import Path
import signal
from statistics import median
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "paired-score"))
from research import (
    bind,
    decode_json,
    digest,
    file_digest,
    interrupt,
    launch,
    measurement_lock,
    read_pinned,
    resource_snapshot,
    stable_environment,
    write_json,
)
from score import GUARDRAILS, compare_metric
from profiling import (
    native_command,
    read_native_capture,
    record_command,
    recorded_events,
    record_event_results,
    recording_failure,
)


WORKLOADS = {
    "affine-f32": (
        "calibrate-affine",
        "affine-direct",
        ("affine-ts", "affine-ves", "flow-ves", "flow-ves-sender"),
    ),
    "scalar-recurrence": (
        "calibrate",
        "direct",
        (
            "inline",
            "caller",
            "cross-thread",
            "managed-ts",
            "managed-ves",
            "flow-ts",
            "flow-ts-sender",
            "dependency-chain",
            "fan-in",
            "bulk",
        ),
    ),
}

SCHEMA_VERSION = 2
COMPLETION_CONTRACT_VERSION = 2


def batch_contract(path, mode):
    flow = path.startswith("flow-")
    return {
        "completion_contract_version": COMPLETION_CONTRACT_VERSION,
        "batch_boundary": "runtime-tail-confirmed" if flow else "caller-done",
        "pacing": "depth-one-notification" if flow else "sequential-caller",
        "instrumentation": (
            ("tail-counter-and-endpoints" if mode == "diagnostic" else "tail-counter")
            if flow
            else "none"
        ),
        "result_ownership": (
            ("owning-report" if path.endswith("-sender") else "borrowed-spans")
            if flow
            else "path-result"
        ),
    }


def validate_design(design):
    if (
        type(design["schema_version"]) is not int
        or design["schema_version"] != SCHEMA_VERSION
        or design["workload"] not in WORKLOADS
    ):
        raise ValueError("invalid lifecycle design schema or workload")
    workload = WORKLOADS[design["workload"]]
    if design["fixed"] == design["candidate"] or any(
        design[role] not in workload[2] for role in ("fixed", "candidate")
    ):
        raise ValueError(
            "lifecycle arms must use the same workload with distinct paths"
        )
    for role in ("fixed", "candidate"):
        scope = batch_contract(design[role], "measurement")
        for key in ("completion_contract_version", "batch_boundary", "pacing"):
            if (
                type(design.get(key)) is not type(scope[key])
                or design[key] != scope[key]
            ):
                raise ValueError(f"lifecycle design differs from {role} {key}")
    count, target, repeats, seed = (
        design[key]
        for key in ("count", "target_ns", "repetitions", "qualification_seed")
    )
    if any(type(value) is not int for value in (count, target, repeats, seed)) or not (
        1 <= count <= 10_000_000
        and 0 <= target <= 1_000_000
        and 6 <= repeats <= 30
        and repeats % 6 == 0
        and 1 <= seed
        and seed + repeats < 1024
        and (target or design["workload"] == "scalar-recurrence")
    ):
        raise ValueError("invalid lifecycle geometry, target or independent seed range")
    if "cpu" in design and (type(design["cpu"]) is not int or design["cpu"] < 0):
        raise ValueError("invalid lifecycle CPU")
    return workload


def natural(row, key):
    value = row.get(key)
    if type(value) is not int or value < 0:
        raise ValueError(f"invalid lifecycle batch {key}")
    return value


def validate_batch(row, path, design, steps, seed, *, mode="measurement"):
    expected = {
        "schema_version": SCHEMA_VERSION,
        "mode": mode,
        "path": path,
        "workload": design["workload"],
        "completed_operations": design["count"],
        "stopped_operations": 0,
        "iterations": steps,
        "seed": seed,
        **batch_contract(path, mode),
    }
    for key, value in expected.items():
        if type(row.get(key)) is not type(value) or row[key] != value:
            raise ValueError(f"lifecycle batch differs from planned {key}")
    for key in ("process_cpu_ns", "wall_ns", "checksum", "busy_retries"):
        natural(row, key)
    if not row["wall_ns"]:
        raise ValueError("wall clock did not resolve lifecycle batch")
    flow = path.startswith("flow-")
    endpoint_fields = (
        "caller_endpoints",
        "runtime_endpoints",
        "trace_losses",
        "endpoint_losses",
        "fence_observed",
        "flow_trace_ns",
    )
    if (mode != "diagnostic" or not flow) and any(
        key in row for key in endpoint_fields
    ):
        raise ValueError("unexpected lifecycle diagnostic endpoints")
    if flow:
        full = natural(row, "full_retries")
        count = design["count"]
        counts = {
            "accepted": count,
            "delivered": count,
            "confirmed_runtime_tails": count,
            "offered": count + row["busy_retries"] + full,
        }
        for key, value in counts.items():
            if type(row.get(key)) is not int or row[key] != value:
                raise ValueError(f"lifecycle batch differs from planned {key}")
        for complete, caller in (
            ("complete_wall_ns", "wall_ns"),
            ("complete_process_cpu_ns", "process_cpu_ns"),
        ):
            if natural(row, complete) < row[caller]:
                raise ValueError(f"{complete} ends before the caller batch")
        natural(row, "shutdown_ns")
        if not natural(row, "runtime_generation"):
            raise ValueError("missing lifecycle runtime generation")
        if mode == "diagnostic":
            return validate_endpoints(row)
    return None


def validate_endpoints(row):
    losses = row.get("trace_losses")
    if (
        not isinstance(losses, list)
        or len(losses) != 3
        or any(type(loss) is not int or loss < 0 for loss in losses)
        or any(losses[:2])  # submission and I/O; the I/O handoff identifies callers
        or natural(row, "endpoint_losses")
    ):
        raise ValueError("lifecycle trace lost endpoints")

    def index(key):
        entries = row.get(key)
        if not isinstance(entries, list) or len(entries) != row["accepted"]:
            raise ValueError(f"invalid lifecycle {key} count")
        by_offer = {}
        for entry in entries:
            offer = natural(entry, "offer_id")
            if natural(entry, "generation") != row["runtime_generation"]:
                raise ValueError("lifecycle endpoint generation differs from batch")
            if not 0 < offer <= row["offered"] or offer in by_offer:
                raise ValueError("unknown or duplicate lifecycle offer ID")
            by_offer[offer] = entry
        return by_offer

    def ordered(*points):
        if any(start > end for start, end in zip(points, points[1:])):
            raise ValueError("lifecycle endpoint order produced a negative interval")

    callers = index("caller_endpoints")
    tails = index("runtime_endpoints")
    if tails.keys() != callers.keys():
        raise ValueError("lifecycle runtime offer IDs differ from caller offer IDs")
    legacy = row.get("flow_trace_ns")
    if not isinstance(legacy, list) or len(legacy) != row["accepted"]:
        raise ValueError("missing lifecycle handoff intervals")
    if losses[2]:
        if any(pair is not None for pair in legacy):
            raise ValueError("lossy CPU trace must leave legacy intervals unavailable")
    elif any(
        not isinstance(pair, list)
        or len(pair) != 2
        or any(type(interval) is not int or interval < 0 for interval in pair)
        for pair in legacy
    ):
        raise ValueError("missing or invalid lifecycle handoff intervals")
    fence = natural(row, "fence_observed")
    sender = row["result_ownership"] == "owning-report"
    samples = []
    latest = 0
    for offer, caller in callers.items():
        tail = tails[offer]
        begin, api, consumer, published, done = (
            natural(caller, key)
            for key in (
                "offer_begin",
                "api_return",
                "consumer_enter",
                "result_published",
                "caller_done",
            )
        )
        handoff, released, enter, returned, complete = (
            natural(tail, key)
            for key in (
                "handoff",
                "slot_released",
                "delivery_enter",
                "delivery_return",
                "runtime_tail_complete",
            )
        )
        ordered(begin, api, done, fence)
        ordered(begin, handoff, enter, consumer, published, returned, complete, fence)
        ordered(published, done)
        capture = None
        if sender:
            capture_begin = natural(tail, "report_capture_begin")
            capture_end = natural(tail, "report_capture_end")
            ordered(handoff, capture_begin, capture_end, released, enter)
            capture = capture_end - capture_begin
        else:
            if any(
                tail.get(key, False) is not None
                for key in ("report_capture_begin", "report_capture_end")
            ):
                raise ValueError("callback receipt must mark report capture absent")
            ordered(returned, released, complete)
        endpoint = max(complete, done)
        latest = max(latest, endpoint)
        samples.append(
            {
                "report_capture_ns": capture,
                "delivery_call_ns": returned - enter,
                "completion_tail_ns": complete - handoff,
                "tail_outside_capture_and_delivery_ns": (
                    complete - handoff - (capture or 0) - (returned - enter)
                ),
                "full_endpoint_ns": endpoint - begin,
            }
        )
    # One shared fence follows the final caller/runtime endpoint in the batch.
    medians = {}
    for key in samples[0]:
        values = [sample[key] for sample in samples if sample[key] is not None]
        medians[key] = median(values) if values else None
    return {
        "samples": len(samples),
        "legacy_flow_trace": "UNAVAILABLE" if losses[2] else "AVAILABLE",
        "fence_after_batch_endpoints_ns": fence - latest,
        "median_ns": medians,
    }


def selected_metric(row, name):
    if row["batch_boundary"] == "runtime-tail-confirmed":
        return row[f"complete_{name}"]
    return row[name]


def evaluate(pairs):
    throughput, cpu_cost, efficiency = [], [], []
    for pair in pairs:
        fixed, candidate, direct = (
            pair[arm] for arm in ("fixed", "candidate", "reference")
        )
        cost = [
            selected_metric(row, "process_cpu_ns") for row in (fixed, candidate, direct)
        ]
        throughput.append(
            tuple(
                Fraction(row["completed_operations"], selected_metric(row, "wall_ns"))
                for row in (fixed, candidate)
            )
        )
        cpu_cost.append(
            tuple(
                (Fraction(cpu, row["completed_operations"]) if cpu else None)
                for cpu, row in zip(cost, (fixed, candidate))
            )
        )
        efficiency.append(
            {
                arm: (Fraction(cost[2], cpu) if cost[2] and cpu else None)
                for arm, cpu in zip(("fixed", "candidate"), cost)
            }
        )
    reports = {
        "completion_throughput": compare_metric("throughput", throughput),
        "process_cpu_per_completion": compare_metric(
            "cpu_seconds_per_on_time", cpu_cost
        ),
    }
    statuses = {row["status"] for row in reports.values()}
    return {
        "status": (
            "FAIL"
            if "fail" in statuses
            else "PASS" if statuses == {"pass"} else "INCONCLUSIVE"
        ),
        "comparisons": reports,
        "scheduling_efficiency_proxy_by_pair": efficiency,
    }


def capture(args, design, stem, command, evidence, *, diagnostic=False):
    binary = bind(args.binary, design["binary_sha256"])
    stdout = args.out / (stem + ".json")
    stderr = args.out / (stem + ".stderr")
    entry = {
        "capture": stdout.name,
        "stderr": stderr.name,
        "argv": [str(binary), *map(str, command)],
        "status": "INVALID",
    }
    profile = None
    if diagnostic:
        if args.profiler:
            profile = args.out / (stem + ".counters.json")
            profiler = bind(args.profiler, args.profiler_sha256)
            entry["profiler_sha256"] = args.profiler_sha256
            entry["argv"] = native_command(profiler, profile, entry["argv"])
        elif args.record_event:
            profile = args.out / (stem + ".perf.data")
            entry["argv"] = record_command(profile, args.record_event, entry["argv"])
    evidence["captures"].append(entry)
    try:
        original_affinity = os.sched_getaffinity(0)
        cpu = evidence["placement"]["logical_cpu"]
        try:
            os.sched_setaffinity(0, {cpu})
            code = launch(
                entry["argv"], stdout, stderr, 180, env=os.environ | {"LC_ALL": "C"}
            )
        finally:
            os.sched_setaffinity(0, original_affinity)
        entry["exit_code"] = code
        if diagnostic and args.record_event:
            observed = (
                recorded_events(profile)
                if profile.exists() and profile.stat().st_size
                else None
            )
            diagnostics = stderr.read_text(errors="replace")
            entry["recording_events"] = record_event_results(
                args.record_event, observed, diagnostics
            )
            reason = recording_failure(diagnostics)
            if (
                code
                and not stdout.stat().st_size
                and not observed
                and (
                    reason != "recording-failed"
                    or "event syntax error" in diagnostics
                    or "unknown tracepoint" in diagnostics
                )
            ):
                entry.update(status="UNSUPPORTED", reason=reason)
                return entry, None
        if code == 77:
            entry.update(
                status="UNSUPPORTED", reason=stderr.read_text(errors="replace").strip()
            )
            return entry, None
        if code:
            raise ValueError(f"{stem} exited {code}")
        raw = decode_json(stdout.read_bytes())
        if raw.get("logical_cpu") != cpu or raw.get("final_logical_cpu") != cpu:
            raise ValueError(f"{stem} reported a CPU outside its frozen placement")
        if diagnostic and args.profiler:
            entry["hardware_counters"] = read_native_capture(
                profile,
                useful_work=(
                    design["count"] if design["workload"] == "affine-f32" else None
                ),
            )
            if entry["hardware_counters"]["status"] == "invalid":
                raise ValueError(f"{stem} missing or invalid hardware counter report")
        return entry, raw
    finally:
        for path in (stdout, stderr):
            if path.exists():
                entry[path.suffix.lstrip(".") + "_sha256"] = file_digest(path)
        if profile and profile.exists():
            entry["profile_artifact"] = profile.name
            entry["profile_sha256"] = file_digest(profile)


def execute(args, evidence):
    with measurement_lock(args.lock) as lock:
        raw = read_pinned(args.design, args.design_sha256)
        design = decode_json(raw)
        calibration, reference, _ = validate_design(design)
        permitted = os.sched_getaffinity(0)
        cpu = design.get("cpu", min(permitted))
        if cpu not in permitted:
            raise ValueError("lifecycle CPU is outside effective affinity")
        environment = stable_environment()
        (args.out / "design.json").write_bytes(raw)
        evidence.update(
            lock=lock,
            design_sha256=digest(raw),
            binary_sha256=design["binary_sha256"],
            placement={"policy": "single-logical-cpu", "logical_cpu": cpu},
            environment=environment,
            before=resource_snapshot(),
        )
        source = None
        if args.frozen:
            frozen_bytes = read_pinned(args.frozen, args.frozen_sha256)
            source = decode_json(frozen_bytes)
            if (
                source["design_sha256"] != evidence["design_sha256"]
                or source["placement"] != evidence["placement"]
            ):
                raise ValueError(
                    "frozen batch differs from diagnostic design or placement"
                )
            (args.out / "source-frozen.json").write_bytes(frozen_bytes)
            evidence["source_frozen_sha256"] = args.frozen_sha256
            steps = source["iterations"]
        else:
            entry, observed = capture(
                args,
                design,
                "calibration",
                (calibration, design["target_ns"]),
                evidence,
            )
            if observed is None:
                return "UNSUPPORTED"
            if (
                observed["mode"] != "calibration"
                or observed["target_ns"] != design["target_ns"]
                or observed["workload"] != design["workload"]
            ):
                raise ValueError("calibration does not match the frozen design")
            steps = observed["iterations"]
            entry["status"] = "PASS"
        if type(steps) is not int or not 0 <= steps <= 2**24:
            raise ValueError("invalid calibration work count")
        paths = {arm: design[arm] for arm in ("fixed", "candidate")} | {
            "reference": reference
        }
        order = [list(arms) for arms in permutations(paths)]
        frozen = {
            "schema_version": SCHEMA_VERSION,
            "completion_contract_version": COMPLETION_CONTRACT_VERSION,
            "design_sha256": evidence["design_sha256"],
            "binary_sha256": evidence["binary_sha256"],
            "paths": paths,
            "receipt_contracts": {
                mode: {arm: batch_contract(path, mode) for arm, path in paths.items()}
                for mode in ("measurement", "diagnostic")
            },
            "placement": evidence["placement"],
            "iterations": steps,
            "count": design["count"],
            "qualification_seed": design["qualification_seed"],
            "balanced_order": order,
            "repetitions": design["repetitions"],
            "thresholds": {
                name: str(GUARDRAILS[name][1])
                for name in ("throughput", "cpu_seconds_per_on_time")
            },
        }
        if source is not None and source != frozen:
            raise ValueError("frozen lifecycle contract or geometry differs")
        write_json(args.out / "frozen.json", frozen)
        evidence["frozen_sha256"] = file_digest(args.out / "frozen.json")
        pairs = []
        last = design["repetitions"] if args.mode == "measurement" else 0
        for slot in range(last + 1):
            seed = design["qualification_seed"] + slot
            rows = {}
            phase = "qualification" if slot == 0 else "measurement"
            for arm in order[(slot - 1) % len(order)]:
                if stable_environment() != environment:
                    raise ValueError("lifecycle measurement environment drifted")
                entry, row = capture(
                    args,
                    design,
                    f"{phase}-{slot:02}-{arm}",
                    (paths[arm], design["count"], steps, "--seed", seed),
                    evidence,
                )
                if row is None:
                    return "UNSUPPORTED"
                if stable_environment() != environment:
                    raise ValueError("lifecycle measurement environment drifted")
                validate_batch(row, paths[arm], design, steps, seed)
                rows[arm] = row
                entry["status"] = "PASS"
            if len({row["checksum"] for row in rows.values()}) != 1:
                raise ValueError("matched arms did not perform equivalent useful work")
            if slot == 0:
                evidence["qualification"] = {"status": "PASS"}
            else:
                pairs.append(rows)
        if args.mode == "diagnostic":
            seed = design["qualification_seed"]
            checksum = rows["reference"]["checksum"]
            statuses = []
            for arm, path in paths.items():
                if stable_environment() != environment:
                    raise ValueError("lifecycle diagnostic environment drifted")
                entry, row = capture(
                    args,
                    design,
                    f"diagnostic-{arm}",
                    (path, design["count"], steps, "--seed", seed, "--trace"),
                    evidence,
                    diagnostic=True,
                )
                if stable_environment() != environment:
                    raise ValueError("lifecycle diagnostic environment drifted")
                if row is not None:
                    phases = validate_batch(
                        row, path, design, steps, seed, mode="diagnostic"
                    )
                    if row["checksum"] != checksum:
                        raise ValueError("diagnostic work differs from qualification")
                    entry["workload_status"] = "PASS"
                    if phases is not None:
                        entry["completion_phases"] = phases
                    available = (
                        entry["hardware_counters"]["status"] == "available"
                        if args.profiler
                        else not args.record_event
                        or any(
                            event["status"] == "available"
                            for event in entry["recording_events"]
                        )
                    )
                    entry["status"] = "PASS" if available else "UNSUPPORTED"
                statuses.append(entry["status"])
            evidence["after"] = resource_snapshot()
            return "PASS" if set(statuses) == {"PASS"} else "UNSUPPORTED"
        if pairs:
            evidence["statistical_evaluation"] = evaluate(pairs)
        evidence["after"] = resource_snapshot()
        return "PASS"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("design", type=Path)
    parser.add_argument("binary", type=Path)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--design-sha256", required=True)
    parser.add_argument(
        "--mode", choices=("qualification", "measurement", "diagnostic"), required=True
    )
    profiler_options = parser.add_mutually_exclusive_group()
    profiler_options.add_argument("--profiler", type=Path)
    profiler_options.add_argument("--record-event", action="append")
    parser.add_argument("--profiler-sha256")
    parser.add_argument("--frozen", type=Path)
    parser.add_argument("--frozen-sha256")
    parser.add_argument(
        "--lock", type=Path, default=Path("/tmp/sched-flow-performance.lock")
    )
    args = parser.parse_args()
    if not args.lock.is_absolute():
        parser.error("measurement lock path must be absolute")
    if args.mode != "diagnostic" and (args.profiler or args.record_event):
        parser.error("profiling requires diagnostic mode")
    if bool(args.profiler) != bool(args.profiler_sha256):
        parser.error("--profiler and --profiler-sha256 must be supplied together")
    if bool(args.frozen) != bool(args.frozen_sha256) or (
        args.frozen and args.mode != "diagnostic"
    ):
        parser.error(
            "--frozen and --frozen-sha256 must be supplied together in diagnostic mode"
        )
    args.out.mkdir()
    signal.signal(signal.SIGTERM, interrupt)
    evidence = {
        "schema_version": SCHEMA_VERSION,
        "completion_contract_version": COMPLETION_CONTRACT_VERSION,
        "execution_mode": args.mode,
        "captures": [],
        "qualification": {"status": "NOT_RUN"},
        "statistical_evaluation": {"status": "NOT_RUN"},
    }
    try:
        evidence["status"] = execute(args, evidence)
    except BlockingIOError:
        evidence.update(status="NOT_RUN", reason="host measurement lock busy")
    except (
        OSError,
        KeyError,
        TypeError,
        ValueError,
        subprocess.SubprocessError,
        KeyboardInterrupt,
    ) as error:
        evidence.update(status="INVALID", reason=str(error) or "interrupted")
    finally:
        write_json(args.out / "evidence.json", evidence, default=float)
    if evidence["status"] != "PASS":
        return 2
    return {"PASS": 0, "FAIL": 1, "INCONCLUSIVE": 3, "NOT_RUN": 0}[
        evidence["statistical_evaluation"]["status"]
    ]


if __name__ == "__main__":
    raise SystemExit(main())
