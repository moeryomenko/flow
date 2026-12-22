"""Audit resource boundaries for the scalar successor SMT capture."""

import request

MODE = "boundary-v1"
FORMAT = "successor-smt-boundary-resources-v1"
DIAGNOSTICS = (
    "rss_sample_bytes",
    "rss_kernel_hwm_bytes",
    "retained_root_sample_bytes",
)


def read_boundary(trial):
    """Validate opt-in process CPU snapshots and preserve sampled diagnostics."""
    if "boundary_resources" not in trial:
        return None
    data = request.fields(
        trial["boundary_resources"],
        "format clock cpu_clock rss_kernel_hwm_reset before after",
    )
    if (
        data["format"] != FORMAT
        or data["clock"] != "CLOCK_MONOTONIC"
        or data["cpu_clock"] != "CLOCK_PROCESS_CPUTIME_ID"
        or type(data["rss_kernel_hwm_reset"]) is not bool
    ):
        raise ValueError("unsupported SMT resource boundary version or clock")
    for side in ("before", "after"):
        boundary = request.fields(
            data[side], "timestamp_ns cpu_ns " + " ".join(DIAGNOSTICS)
        )
        request.natural(boundary["timestamp_ns"])
        for name in ("cpu_ns", *DIAGNOSTICS):
            if boundary[name] is not None:
                request.natural(boundary[name])
    before, after = data["before"], data["after"]
    if (
        not before["timestamp_ns"]
        <= trial["origin_ns"]
        < trial["end_ns"]
        <= after["timestamp_ns"]
    ):
        raise ValueError("SMT resource interval does not cover the offer window")
    cpu = cpu_delta([before["cpu_ns"], after["cpu_ns"]])
    return {
        "interval_ns": [before["timestamp_ns"], after["timestamp_ns"]],
        "cpu_ns": cpu,
        "rss_kernel_hwm_reset": data["rss_kernel_hwm_reset"],
        "diagnostics": [
            {name: side[name] for name in DIAGNOSTICS} for side in (before, after)
        ],
    }


def cpu_delta(counters):
    if not isinstance(counters, list) or len(counters) != 2:
        raise ValueError("invalid SMT CPU counter pair")
    before, after = counters
    for value in counters:
        if value is not None:
            request.natural(value)
    if before is None or after is None:
        return None
    if after < before:
        raise ValueError("SMT CPU counter moved backwards")
    return after - before


OBSERVATION_FORMAT = "successor-smt-resource-observation-v1"
BYTE_METRICS = ("peak_retained_bytes", "incremental_peak_rss_bytes")
MAX_CHANGES = 1_000_000


def byte_peak(ledger, interval, *, incremental):
    """Reconcile a trusted, complete byte-change history within one block."""
    request.fields(ledger, "baseline_bytes end_bytes lost_records changes")
    baseline = request.natural(ledger["baseline_bytes"])
    expected_end = request.natural(ledger["end_bytes"])
    lost = request.natural(ledger["lost_records"])
    changes = ledger["changes"]
    if not isinstance(changes, list) or len(changes) > MAX_CHANGES:
        raise ValueError("invalid SMT resource change coverage")
    current = peak = baseline
    previous, end = interval
    for sequence, change in enumerate(changes):
        request.fields(change, "sequence timestamp_ns delta_bytes")
        stamp = request.natural(change["timestamp_ns"])
        delta = change["delta_bytes"]
        if (
            request.natural(change["sequence"]) != sequence
            or not previous <= stamp <= end
            or type(delta) is not int
            or not -(2**63) < delta < 2**63
        ):
            raise ValueError("invalid SMT resource change order or value")
        current += delta
        if not lost:
            request.natural(current)
        peak = max(peak, current)
        previous = stamp
    if lost:
        return None
    if current != expected_end:
        raise ValueError("SMT resource ledger end does not reconcile")
    return peak - baseline if incremental else peak


def reconcile(boundary, external, block_sha256, classes, cpu_count):
    """Use only the captured CPU counter and independently bound resource evidence."""
    values = {"@run": {}}
    if boundary["cpu_ns"] is not None:
        values["@run"]["cpu_ns"] = boundary["cpu_ns"]
    interval = boundary["interval_ns"]
    total_cpu_bound = (interval[1] - interval[0]) * cpu_count
    if external is not None:
        request.fields(external, "format capture_sha256 interval_ns scopes")
        if (
            external["format"] != OBSERVATION_FORMAT
            or external["capture_sha256"] != block_sha256
            or request.canonical(external["interval_ns"]) != request.canonical(interval)
        ):
            raise ValueError("independent SMT resource observation binding mismatch")
        scopes = external["scopes"]
        if not isinstance(scopes, dict) or set(scopes) - {"@run", *classes}:
            raise ValueError("invalid SMT resource population scope")
        for scope, metrics in scopes.items():
            if not isinstance(metrics, dict) or set(metrics) - {
                "cpu_ns",
                *BYTE_METRICS,
            }:
                raise ValueError("unknown SMT resource metric")
            result = values.setdefault(scope, {})
            for metric, evidence in metrics.items():
                if evidence is None:
                    continue
                value = (
                    cpu_delta(evidence)
                    if metric == "cpu_ns"
                    else byte_peak(
                        evidence,
                        interval,
                        incremental=metric == "incremental_peak_rss_bytes",
                    )
                )
                if value is not None:
                    if metric in result and result[metric] != value:
                        raise ValueError("independent SMT CPU counter mismatch")
                    result[metric] = value

    run_cpu = values["@run"].get("cpu_ns", total_cpu_bound)
    if (
        run_cpu > total_cpu_bound
        or sum(values.get(name, {}).get("cpu_ns", 0) for name in classes) > run_cpu
    ):
        raise ValueError("SMT CPU counters exceed the observed scope")
    run_retained = values["@run"].get("peak_retained_bytes")
    if run_retained is not None and any(
        values.get(name, {}).get("peak_retained_bytes", 0) > run_retained
        for name in classes
    ):
        raise ValueError("class retention exceeds the SMT run peak")
    return values


def summarize(blocks, classes):
    """Aggregate only metrics with evidence from every block of this arm."""
    scopes = (*classes, "@run")
    counts, resources = {}, {}
    for scope in scopes:
        counts[scope], resources[scope] = {}, {}
        for metric in ("cpu_ns", *BYTE_METRICS):
            samples = [block.get(scope, {}).get(metric) for block in blocks]
            counts[scope][metric] = sum(value is not None for value in samples)
            if samples and counts[scope][metric] == len(samples):
                resources[scope][metric] = (
                    sum(samples) if metric == "cpu_ns" else max(samples)
                )
    return resources, counts
