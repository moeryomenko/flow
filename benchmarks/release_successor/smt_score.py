"""Successor scorer for preregistered scalar SMT arms."""

import copy
import io
import math
import tempfile
from decimal import Decimal
from fractions import Fraction

import exact_ranks
import metric_registry

import native_geometry
import request
import smt_arm
import smt_block
import smt_metrics
import smt_resources
import smt_whole_arm

ADAPTER = "successor-smt-blocks-v1"
ARMS = smt_arm.ARMS
PLAN_FORMAT = "paired-score-plan-v1"


def limits(geometry, slots):
    """Expand the independently pinned geometry to its whole-cell bounds."""
    blocks = geometry["blocks"] * slots
    return {
        "blocks": blocks,
        "offers": blocks * sum(geometry["offers_per_block"].values()),
        "duration_ns": blocks
        * sum(
            geometry[name]
            for name in ("warmup_ns", "measurement_ns", "drain_ns", "quiescence_ns")
        ),
        "file_bytes": blocks * geometry["file_bytes"],
        "record_bytes": blocks * geometry["record_bytes"],
        "memory_bytes": geometry["memory_bytes"],
        "scratch_bytes": geometry["scratch_bytes"],
    }


def combined_digest(digests):
    return request.sha(b"".join(bytes.fromhex(digest) for digest in digests))


def validate_plan(scorer, plan, cell, phase, build):
    """Bind the plan to the authenticated cell and build before any capture IO."""
    request.fields(
        plan,
        "format adapter case load classes objective settings absolute primary reserve",
    )
    if plan["format"] != PLAN_FORMAT or plan["adapter"] != ADAPTER:
        raise ValueError("invalid SMT score plan version")
    if cell["family"] != "saturated-smt":
        raise ValueError("SMT adapter requires saturated-smt")
    geometry = cell["geometry"]
    classes = plan["classes"]
    if (
        classes
        != [
            name for name in smt_metrics.CLASSES if name in geometry["offers_per_block"]
        ]
        or not classes
    ):
        raise ValueError("invalid SMT class population")
    if set(classes) != set(geometry["offers_per_block"]):
        raise ValueError("unknown SMT class population")
    settings = plan["settings"]
    fields = "block_controls contrast progress_budget_ns"
    if isinstance(settings, dict) and "resource_mode" in settings:
        fields += " resource_mode"
        if settings["resource_mode"] != smt_resources.MODE:
            raise ValueError("unsupported SMT resource mode")
    request.fields(settings, fields)
    if request.canonical(settings) != request.canonical(cell["controls"]):
        raise ValueError("SMT controls differ from the manifest")
    contrast = request.fields(settings["contrast"], "fixed candidate")
    if set(contrast.values()) != {"fixed1", "fixed2"}:
        raise ValueError("unsupported SMT contrast")
    progress = settings["progress_budget_ns"]
    if not isinstance(progress, dict) or set(progress) != set(classes):
        raise ValueError("invalid SMT progress budgets")
    for value in progress.values():
        request.natural(value)

    objective = request.fields(plan["objective"], "kind targets")
    kind, targets = objective["kind"], objective["targets"]
    if (
        not isinstance(targets, list)
        or any(not isinstance(target, str) for target in targets)
        or len(targets) != len(set(targets))
        or not (
            (kind == "guardrails" and not targets)
            or (kind == "latency" and targets and set(targets) <= set(classes))
            or (kind == "cost" and len(targets) == 1 and targets[0] in scorer.COSTS[:2])
        )
    ):
        raise ValueError("invalid SMT objective")
    for scope, metrics in plan["absolute"].items():
        allowed = (
            set(scorer.COSTS) if scope == "@run" else {"throughput", "goodput", "p99"}
        )
        if scope in classes and len(classes) > 1:
            allowed.update(scorer.COSTS)
        if (
            scope not in {"@run", *classes}
            or not isinstance(metrics, dict)
            or set(metrics) - allowed
        ):
            raise ValueError("invalid SMT absolute metric")
        for value in metrics.values():
            if (
                type(value) not in (int, float, Decimal)
                or not math.isfinite(value)
                or value < 0
                or (type(value) is Decimal and abs(value.as_tuple().exponent) > 1024)
            ):
                raise ValueError("invalid SMT absolute bound")

    primary, reserve = plan["primary"], plan["reserve"]
    if (
        not isinstance(primary, list)
        or not isinstance(reserve, list)
        or (len(primary), len(reserve))
        != ((6, 0) if phase == "calibration" else (16, 2))
    ):
        raise ValueError("invalid SMT phase slots")
    coordinate_slots = []
    common_arms = None
    for coordinate, slot in enumerate(primary + reserve):
        request.fields(slot, "id order ledger_sha256 arm_descriptor")
        descriptor = request.fields(
            slot["arm_descriptor"],
            "adapter order geometry controls build arms blocks ledger_sequence_sha256 effective_work_sha256",
        )
        request.id_(slot["id"])
        if (
            descriptor["adapter"] != ADAPTER
            or descriptor["order"] != slot["order"]
            or request.canonical(descriptor["geometry"]) != request.canonical(geometry)
            or request.canonical(descriptor["controls"]) != request.canonical(settings)
            or descriptor["build"] != build
            or request.sha(request.canonical(descriptor))
            != request.digest(slot["ledger_sha256"])
        ):
            raise ValueError("SMT slot descriptor binding mismatch")
        arms = request.fields(descriptor["arms"], "fixed candidate")
        for arm in ARMS:
            request.digest(request.fields(arms[arm], "binary_sha256")["binary_sha256"])
        if common_arms is not None and common_arms != arms:
            raise ValueError("SMT binary roles vary across slots")
        common_arms = arms
        coordinate_slots.append(
            dict(
                id=slot["id"],
                order=slot["order"],
                coordinate=coordinate,
                blocks=descriptor["blocks"],
            )
        )

    def project(arm_plan, block):
        controls = request.fields(block, "controls")["controls"]
        if (
            controls["workload"] != "scalar-integer"
            or controls["policy"] != contrast["fixed"]
            or request.canonical(
                {
                    k: v
                    for k, v in controls.items()
                    if k not in ("seed", "steps", "policy")
                }
            )
            != request.canonical(settings["block_controls"])
        ):
            raise ValueError("SMT block controls differ from the committed profile")
        return smt_arm._project(arm_plan, block)

    projections = native_geometry.validate_plan(
        dict(
            version=1,
            phase=phase,
            cell=[cell[name] for name in ("family", "case", "load")],
            geometry=geometry,
            slots=coordinate_slots,
        ),
        limits(geometry, len(coordinate_slots)),
        project,
    )
    result = {}
    for slot, blocks in zip(primary + reserve, projections, strict=True):
        descriptor = slot["arm_descriptor"]
        if (
            combined_digest(blocks) != descriptor["ledger_sequence_sha256"]
            or combined_digest(sorted(blocks)) != descriptor["effective_work_sha256"]
        ):
            raise ValueError("SMT effective block commitment mismatch")
        result[slot["id"]] = list(blocks)
    return result


class _EnvelopeBlocks:
    def __init__(self, sizes, read):
        self.sizes = sizes
        self._read = read

    def __len__(self):
        return len(self.sizes)

    def __iter__(self):
        for size in self.sizes:
            block = self._read(size)
            if len(block) != size:
                raise ValueError("truncated SMT capture block")
            yield block
            del block


def _read_envelope(read, readline, geometry):
    """Read the bounded canonical header and expose ordered blocks lazily."""
    header_line = readline(smt_whole_arm.MAX_DESCRIPTOR_BYTES)
    if not header_line.endswith(b"\n"):
        raise ValueError("missing SMT capture header")
    header_bytes = header_line[:-1]
    header = request.fields(
        request.parse(header_bytes), "format descriptor block_sizes"
    )
    descriptor = request.fields(
        header["descriptor"], "format plan_sha256 binary_sha256 blocks"
    )
    sizes = header["block_sizes"]
    if (
        header["format"] != "successor-smt-arm-envelope-v1"
        or request.canonical(header) != header_bytes
        or not isinstance(sizes, list)
        or len(sizes) != geometry["blocks"]
        or any(
            type(size) is not int
            or not 0
            < size
            <= min(
                smt_block.MAX_BYTES, geometry["file_bytes"], geometry["record_bytes"]
            )
            for size in sizes
        )
    ):
        raise ValueError("invalid SMT capture envelope")
    return descriptor, _EnvelopeBlocks(sizes, read)


def _metrics(observation, classes):
    duration = observation["duration_ns"]
    metrics = {}
    for kind in classes:
        counts = observation["classes"][kind]
        offered, due = counts["offered"], counts["due"]
        known = counts["cutoff_admission_unknown"] == 0
        metrics[kind] = {
            "rejection": Fraction(counts["rejected"], offered),
            "deadline_failure": (
                Fraction(counts["deadline_failures"], due) if due else None
            ),
            "unfinished": Fraction(counts["unfinished"], offered) if known else None,
            "oldest_age_ns": (
                (counts["oldest_accepted_unfinished_ns"] or 0) if known else None
            ),
            "throughput": Fraction(counts["completed"] * 10**9, duration),
            "goodput": Fraction(counts["on_time"] * 10**9, duration),
            "p99": counts["exact_timing"]["offer_to_completion_ns"]["p99"],
        }
    return metrics


def _replay_arm(scorer, plan, slot, coordinate, arm, raw, source, phase, scratch):
    """Replay trusted immutable diagnostic bytes using the stream parser."""
    with io.BytesIO(raw) as stream:
        result = _read_arm(
            scorer,
            plan,
            slot,
            coordinate,
            arm,
            stream.read,
            stream.readline,
            source,
            phase,
            scratch,
        )
        if stream.read(1):
            raise ValueError("trailing bytes in capture")
        return result


def _read_arm(
    scorer,
    plan,
    slot,
    coordinate,
    arm,
    read,
    readline,
    source,
    phase,
    scratch,
    resource_observations=None,
    resource_cpu_count=0,
    budgeted=False,
):
    import captures

    pair = slot["arm_descriptor"]
    geometry = pair["geometry"]
    policy = plan["settings"]["contrast"][arm]
    build = {key: pair["build"][key] for key in ("revision", "tree")} | pair["arms"][
        arm
    ]
    arm_plan = dict(
        format="successor-smt-arm-plan-v1",
        phase=phase,
        cell=["saturated-smt", plan["case"], plan["load"]],
        slot_id=slot["id"],
        coordinate=coordinate,
        order=slot["order"],
        arm=arm,
        policy=policy,
        build=build,
        geometry=geometry,
        blocks=[
            {"controls": block["controls"] | {"policy": policy}}
            for block in pair["blocks"]
        ],
    )
    descriptor, blocks = _read_envelope(read, readline, geometry)
    plan_raw, descriptor_raw = map(request.canonical, (arm_plan, descriptor))
    max_samples = sum(geometry["offers_per_block"].values()) * geometry["blocks"]
    observation = smt_whole_arm.inspect(
        plan_raw,
        request.sha(plan_raw),
        descriptor_raw,
        request.sha(descriptor_raw),
        blocks,
        expected_build=build,
        geometry_limits=limits(geometry, 1),
        budgets=dict(
            bytes=sum(blocks.sizes),
            records=geometry["blocks"] * smt_block.MAX_RECORDS,
            samples=max_samples,
            scratch_bytes=geometry["scratch_bytes"],
            working_bytes=exact_ranks.MIN_WORKING_BYTES,
        ),
        scratch_dir=scratch,
        scorer=scorer,
        accounting=captures,
        progress_budget_ns=plan["settings"]["progress_budget_ns"],
        resource_mode=plan["settings"].get("resource_mode"),
        resource_observations=resource_observations,
        resource_cpu_count=resource_cpu_count,
        budgeted=budgeted,
    )
    classes = plan["classes"]
    metrics = _metrics(observation, classes)
    boundaries = observation["block_boundaries_ns"]
    resource_report = {}
    if "block_resources" in observation:
        blocks = observation["block_resources"]
        resources, counts = smt_resources.summarize(
            [block["values"] for block in blocks], classes
        )
        for scope in (*classes, "@run"):
            if scope == "@run":
                on_time = sum(
                    observation["classes"][kind]["on_time"] for kind in classes
                )
            else:
                on_time = observation["classes"][scope]["on_time"]
            metrics.setdefault(scope, {}).update(
                captures.resource_metrics(resources[scope], on_time)
            )
        resource_report.update(
            block_resources=blocks,
            resources=resources,
            resource_observation_blocks=counts,
        )
    quality = [
        reason
        for reason in observation["capture_quality_problems"]
        if reason.endswith("offers never submitted")
    ]
    status = {
        name: {
            metric: "unavailable" if value is None else "observed"
            for metric, value in values.items()
        }
        for name, values in metrics.items()
    }
    audited = {
        "classes": {kind: observation["classes"][kind] for kind in classes},
        "duration_ns": observation["duration_ns"],
        "uncaptured_offers": 0,
    }
    problems = observation["observation_problems"]
    if resource_report or budgeted:
        entries = metric_registry._requirements(
            scorer, "saturated-smt", classes, budgeted=budgeted
        )
        population = metric_registry.normalize_native_observations(
            entries,
            {"matched": True, "audit": audited, "metric_observations": status}
            | resource_report,
            geometry["blocks"],
        )
        problems = metric_registry.validate_observations(entries, population)
    unavailable = [
        reason for reason in problems if reason.startswith("unavailable observation:")
    ]
    return {
        **source,
        "matched": True,
        "observed_effective_work_sha256": pair["effective_work_sha256"],
        "started_monotonic_ns": boundaries[0][0],
        "finished_monotonic_ns": boundaries[-1][1],
        "block_boundaries_ns": boundaries,
        "block_sha256s": [entry["sha256"] for entry in descriptor["blocks"]],
        "hard_failures": observation["hard_failures"],
        "unavailable": unavailable,
        "quality_reasons": quality,
        "metrics": metrics,
        "metric_observations": status,
        "audit": audited,
        **resource_report,
    }


def _pair(slot, arms):
    pair = slot | {
        "arms": arms,
        "status": "missing",
        "replaceable": False,
        "reasons": [],
    }
    if len(arms) != 2:
        pair["reasons"].append("missing arm capture")
        return pair
    first, second = ARMS if slot["order"] == "fixed-first" else ARMS[::-1]
    if arms[first]["finished_monotonic_ns"] > arms[second]["started_monotonic_ns"]:
        raise ValueError("SMT capture intervals contradict the planned arm order")
    reasons = [
        f"{arm}: {reason}"
        for arm, report in arms.items()
        for reason in report["quality_reasons"]
    ]
    if reasons:
        pair.update(
            status="invalid",
            reasons=reasons,
            replaceable=not any(report["hard_failures"] for report in arms.values()),
        )
    else:
        pair["status"] = "observed"
    return pair


def _compare(scorer, plan, primary, reserve, *, budgeted=False):
    intervals = sorted(
        (
            min(arm["started_monotonic_ns"] for arm in pair["arms"].values()),
            max(arm["finished_monotonic_ns"] for arm in pair["arms"].values()),
            pair["id"],
        )
        for pair in primary + reserve
        if pair["arms"]
    )
    overlapping, frontier, owner = set(), -1, None
    for start, end, pair_id in intervals:
        if start < frontier:
            overlapping.update((owner, pair_id))
        if end > frontier:
            frontier, owner = end, pair_id
    for pair in primary + reserve:
        if pair["id"] in overlapping:
            pair["reasons"].append("pair execution intervals overlap")
            pair["replaceable"] = False
            if pair["status"] == "observed":
                pair["status"] = "unqualified"

    selected = primary.copy()
    for extra in reserve:
        if extra["status"] == "missing":
            continue
        eligible = [
            i
            for i, pair in enumerate(selected)
            if pair["order"] == extra["order"] and pair["replaceable"]
        ]
        if not eligible:
            extra["reasons"].append("no eligible invalid primary of the same order")
        elif extra["status"] == "observed":
            i = eligible[0]
            extra["replaces"] = selected[i]["id"]
            selected[i] = extra
    hard = [
        {"pair": pair["id"], "arm": arm, "reason": reason}
        for pair in primary + reserve
        for arm, report in pair["arms"].items()
        for reason in report["hard_failures"]
    ]
    bounded = all(pair["status"] == "observed" for pair in selected)

    def compare(scope, metric, *, objective=False, alpha=Fraction(1, 20)):
        absolute = plan["absolute"].get(scope, {}).get(metric)
        return scorer.compare_metric(
            metric,
            [
                (
                    tuple(
                        pair["arms"][arm]["metrics"].get(scope, {}).get(metric)
                        for arm in ARMS
                    )
                    if pair["status"] == "observed"
                    else (None, None)
                )
                for pair in selected
            ],
            absolute=(
                Fraction(str(absolute)) if bounded and absolute is not None else None
            ),
            objective=objective,
            alpha=alpha,
        )

    class_metrics = (
        scorer.GUARDRAILS if len(plan["classes"]) > 1 else scorer.CLASS_METRICS
    )
    comparisons = {
        scope: {metric: compare(scope, metric) for metric in metrics}
        for scope, metrics in [(kind, class_metrics) for kind in plan["classes"]]
        + [("@run", scorer.COSTS)]
    }
    goal, objectives = plan["objective"], {}
    for target in goal["targets"]:
        scope, metric = (
            (target, "p99") if goal["kind"] == "latency" else ("@run", target)
        )
        objectives[target] = compare(
            scope, metric, objective=True, alpha=Fraction(1, 20 * len(goal["targets"]))
        )
    guards = {
        item["status"] for metrics in comparisons.values() for item in metrics.values()
    }
    goals = {item["status"] for item in objectives.values()}
    status = "inconclusive"
    if hard or "fail" in guards or goals == {"fail"}:
        status = "fail"
    elif (
        guards == {"pass"}
        and (not objectives or "pass" in goals)
        and not any(
            arm["unavailable"] for pair in selected for arm in pair["arms"].values()
        )
    ):
        status = "pass"
    return {
        "format": "paired-score-report-v1",
        "case": plan["case"],
        "load": plan["load"],
        "adapter": ADAPTER,
        "authorizes_run": False,
        "status": status,
        "release_status": "inconclusive",
        "release_reason": "SMT replay requires independent custody and complete metric populations",
        "tail_floors": (
            {"p99": scorer.TAIL_FLOORS["p99"]} if budgeted else scorer.TAIL_FLOORS
        ),
        "primary": primary,
        "reserve": reserve,
        "selected": [pair["id"] for pair in selected],
        "hard_failures": hard,
        "comparisons": comparisons,
        "objective": goal | {"comparisons": objectives},
    }


def replay(
    scorer,
    plan,
    receipts,
    phase,
    scope,
    consume_capture,
    max_total_bytes,
    resource_observations=None,
    budgeted=False,
):
    """Replay already bound receipts, charging each read to the cell budget."""
    geometry = plan["primary"][0]["arm_descriptor"]["geometry"]
    block_controls = plan["settings"]["block_controls"]
    cpus = {cpu for core in block_controls["cores"] for cpu in core.values()}
    cpus.add(block_controls["coordinator"])
    if block_controls["background_cpu"] >= 0:
        cpus.add(block_controls["background_cpu"])
    if (
        not cpus.issubset(scope["cpus"])
        or geometry["memory_bytes"] > scope["memory_max_bytes"]
        or geometry["scratch_bytes"] > scope["scratch_max_bytes"]
    ):
        raise ValueError("SMT geometry exceeds the independent capture scope")

    envelope_bytes = smt_whole_arm.MAX_DESCRIPTOR_BYTES + geometry["blocks"] * min(
        geometry["file_bytes"], geometry["record_bytes"], smt_block.MAX_BYTES
    )
    external = (
        {} if resource_observations is None else copy.deepcopy(resource_observations)
    )
    capture_keys = {
        (slot, arm)
        for slot, receipt in receipts["pairs"].items()
        for arm in ARMS
        if arm in receipt
    }
    if (
        not isinstance(external, dict)
        or set(external) - capture_keys
        or (external and plan["settings"].get("resource_mode") != smt_resources.MODE)
        or any(
            not isinstance(rows, list) or len(rows) != geometry["blocks"]
            for rows in external.values()
        )
    ):
        raise ValueError("invalid independent SMT resource observation coverage")
    captures_seen, blocks_seen = set(), set()
    for receipt in receipts["pairs"].values():
        for arm in ARMS:
            if arm not in receipt:
                continue
            pin = receipt[arm]["sha256"]
            if pin in captures_seen:
                raise ValueError("SMT capture envelope reused")
            captures_seen.add(pin)

    total, groups = 0, []
    coordinate = 0
    with tempfile.TemporaryDirectory(prefix="sched-flow-smt-score-") as scratch:
        for group in ("primary", "reserve"):
            pairs = []
            for slot in plan[group]:
                receipt = receipts["pairs"].get(slot["id"], {})
                arms = {}
                for arm in ARMS if slot["order"] == "fixed-first" else ARMS[::-1]:
                    if arm not in receipt:
                        continue
                    source = receipt[arm]

                    def consume(read, readline):
                        return _read_arm(
                            scorer,
                            plan,
                            slot,
                            coordinate,
                            arm,
                            read,
                            readline,
                            source,
                            phase,
                            scratch,
                            resource_observations=external.get((slot["id"], arm)),
                            resource_cpu_count=len(scope["cpus"]),
                            budgeted=budgeted,
                        )

                    observed, length = consume_capture(
                        source, min(envelope_bytes, max_total_bytes - total), consume
                    )
                    total += length
                    if blocks_seen.intersection(observed["block_sha256s"]):
                        raise ValueError("SMT raw capture block reused")
                    blocks_seen.update(observed["block_sha256s"])
                    arms[arm] = observed
                pairs.append(_pair(slot, arms))
                coordinate += 1
            groups.append(pairs)
    return _compare(scorer, plan, *groups, budgeted=budgeted)
