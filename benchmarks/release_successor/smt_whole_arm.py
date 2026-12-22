"""Replay one pinned scalar SMT arm into exact frozen metric populations."""

import re
from contextlib import ExitStack

import exact_ranks
import native_geometry
import request
import smt_arm
import smt_block
import smt_metrics
import smt_payload
import smt_resources


MAX_DESCRIPTOR_BYTES = 1024 * 1024
SUM_FIELDS = smt_metrics.POPULATION_COUNTS + (
    "deadline_failures",
    "cutoff_admission_unknown",
    "offers_without_deadline",
)


def _pinned(raw, pin, label):
    request.digest(pin)
    if (
        type(raw) is not bytes
        or not 0 < len(raw) <= MAX_DESCRIPTOR_BYTES
        or request.sha(raw) != pin
    ):
        raise ValueError(f"{label} pin or size mismatch")
    return request.parse(raw)


def _identity(plan, expected_build):
    build = request.fields(plan["build"], "revision tree binary_sha256")
    if build != expected_build:
        raise ValueError("SMT arm build mismatch")
    request.digest(build["binary_sha256"])
    if any(
        not isinstance(build[key], str)
        or re.fullmatch(r"[0-9a-f]{40}(?:[0-9a-f]{24})?", build[key]) is None
        for key in ("revision", "tree")
    ):
        raise ValueError("invalid SMT arm build identity")
    cell = plan["cell"]
    if (
        plan["format"] != "successor-smt-arm-plan-v1"
        or plan["phase"] not in ("calibration", "held-out")
        or not isinstance(cell, list)
        or len(cell) != 3
        or cell[0] != "saturated-smt"
        or any(not isinstance(value, str) or not value for value in cell)
        or plan["arm"] not in smt_arm.ARMS
        or plan["policy"] not in ("fixed1", "fixed2")
    ):
        raise ValueError("invalid SMT arm selection")
    request.id_(plan["slot_id"])
    coordinate = request.natural(plan["coordinate"])
    slots = 6 if plan["phase"] == "calibration" else 18
    if coordinate >= slots or plan["order"] != (
        "fixed-first" if coordinate % 2 == 0 else "candidate-first"
    ):
        raise ValueError("invalid SMT arm slot coordinate or order")


def _check_blocks(plan, descriptor, captures, geometry_limits):
    native_geometry.validate_geometry(plan["geometry"], geometry_limits, count=1)
    expected_count = plan["geometry"]["blocks"]
    blocks, pins = plan["blocks"], descriptor["blocks"]
    if (
        type(blocks) is not list
        or type(pins) is not list
        or not len(blocks) == len(pins) == len(captures) == expected_count
    ):
        raise ValueError("incomplete SMT arm block coverage")
    seen = set()
    common = None
    for ordinal, (block, pin) in enumerate(zip(blocks, pins, strict=True)):
        controls = request.fields(block, "controls")["controls"]
        if (
            type(controls) is not dict
            or controls.get("workload") != "scalar-integer"
            or controls.get("policy") != plan["policy"]
        ):
            raise ValueError(
                "SMT arm block differs from the selected workload or policy"
            )
        smt_arm._project(plan, block)
        invariant = {
            key: value
            for key, value in controls.items()
            if key not in ("seed", "steps")
        }
        if common is not None and invariant != common:
            raise ValueError("SMT arm controls changed between blocks")
        common = invariant
        pin = request.fields(pin, "ordinal sha256")
        if type(pin["ordinal"]) is not int or pin["ordinal"] != ordinal:
            raise ValueError("SMT arm block order mismatch")
        digest = request.digest(pin["sha256"])
        if digest in seen:
            raise ValueError("SMT arm capture reused")
        seen.add(digest)


def _check_capture(raw, digest, geometry):
    if (
        type(raw) is not bytes
        or not 0
        < len(raw)
        <= min(geometry["file_bytes"], geometry["record_bytes"], smt_block.MAX_BYTES)
        or request.sha(raw) != digest
    ):
        raise ValueError("SMT arm block pin or byte bound mismatch")
    count = raw.count(b"\n")
    if (
        not 0 < count <= smt_block.MAX_RECORDS
        or b"\r" in raw
        or not raw.endswith(b"\n")
    ):
        raise ValueError("SMT arm block record bound mismatch")
    return count


def inspect(
    plan_raw,
    plan_sha256,
    descriptor_raw,
    descriptor_sha256,
    captures,
    *,
    expected_build,
    geometry_limits,
    budgets,
    scratch_dir,
    scorer,
    accounting,
    progress_budget_ns=None,
    resource_mode=None,
    resource_observations=None,
    resource_cpu_count=0,
    budgeted=False,
):
    """Audit the ordered blocks of one selected arm and compute pooled exact ranks.

    The host independently supplies immutable plan and descriptor pins, the
    verified build identity, limits, and frozen scorer and accounting modules.
    The sized capture iterable is consumed once. Blocks must share a
    monotonic clock. The pinned descriptor binds each
    capture digest to the selected build and plan. Raw SMT records do not
    themselves attest the identity of the producer binary. Samples are retained
    in bounded packed scratch files and ranked with the existing exact
    selector. This diagnostic does not establish custody or release readiness.
    """
    plan = request.fields(
        _pinned(plan_raw, plan_sha256, "SMT arm plan"),
        "format phase cell slot_id coordinate order arm policy build geometry blocks",
    )
    descriptor = request.fields(
        _pinned(descriptor_raw, descriptor_sha256, "SMT arm descriptor"),
        "format plan_sha256 binary_sha256 blocks",
    )
    _identity(plan, expected_build)
    if (
        descriptor["format"] != "successor-smt-arm-capture-v1"
        or descriptor["plan_sha256"] != plan_sha256
        or descriptor["binary_sha256"] != plan["build"]["binary_sha256"]
    ):
        raise ValueError("SMT arm descriptor binding mismatch")
    budgets = request.fields(
        budgets, "bytes records samples scratch_bytes working_bytes"
    )
    if (
        not all(
            type(value) is int and 0 <= value <= exact_ranks.MAX_INT64
            for value in budgets.values()
        )
        or not budgets["bytes"]
        or not budgets["records"]
        or budgets["working_bytes"] < exact_ranks.MIN_WORKING_BYTES
        or scratch_dir is None
    ):
        raise ValueError("invalid SMT arm replay budgets")
    _check_blocks(plan, descriptor, captures, geometry_limits)
    if resource_observations is None:
        resource_observations = [None] * len(captures)
    if (
        not isinstance(resource_observations, list)
        or len(resource_observations) != len(captures)
        or (
            resource_mode is None
            and any(item is not None for item in resource_observations)
        )
        or (
            resource_mode is not None
            and (
                resource_mode != smt_resources.MODE
                or type(resource_cpu_count) is not int
                or resource_cpu_count <= 0
            )
        )
    ):
        raise ValueError("invalid independent SMT resource coverage")
    block_resources = []

    with ExitStack() as stack:
        classes = {
            name: dict.fromkeys(SUM_FIELDS, 0) | {"oldest_accepted_unfinished_ns": None}
            for name in smt_metrics.CLASSES
        }
        samples = exact_ranks.SampleFiles(
            stack,
            classes,
            directory=scratch_dir,
            max_samples=budgets["samples"],
            max_scratch_bytes=budgets["scratch_bytes"],
        )
        size = records = 0
        duration = payloads = 0
        previous_finish = None
        boundaries, hard = [], set()
        captured = iter(captures)
        for spec, pin, external in zip(
            plan["blocks"], descriptor["blocks"], resource_observations, strict=True
        ):
            raw = next(captured, None)
            records += _check_capture(raw, pin["sha256"], plan["geometry"])
            size += len(raw)
            if size > budgets["bytes"] or records > budgets["records"]:
                raise ValueError("SMT arm combined capture budget exceeded")
            controls = spec["controls"]
            block = smt_block.verified_block(
                raw, pin["sha256"], controls, (plan["policy"],)
            )
            start, end = block["measurement_window_ns"]
            if (
                previous_finish is not None
                and start - controls["warmup_ns"] < previous_finish
            ):
                raise ValueError("SMT arm capture order or block intervals overlap")
            previous_finish = max(
                end,
                max(
                    (
                        row.get("retired_ns", row.get("decided_ns", end))
                        for row in block["offers"]
                    ),
                    default=end,
                ),
            )
            payloads += smt_payload.verify(block)["checked"]
            if previous_finish - end > plan["geometry"]["drain_ns"]:
                if progress_budget_ns is None:
                    raise ValueError(
                        "SMT arm observed retirement exceeds the drain bound"
                    )
                hard.add("drain exceeded the fixture budget")
            origin = start - controls["warmup_ns"]
            interval = (origin, previous_finish)
            boundary = block.get("boundary_resources")
            if resource_mode is not None:
                if boundary is None:
                    raise ValueError("SMT block resource mode differs from the plan")
                first, last = boundary["interval_ns"]
                slack = plan["geometry"]["quiescence_ns"]
                if not (
                    origin - slack <= first <= origin
                    and previous_finish <= last <= previous_finish + slack
                ):
                    raise ValueError(
                        "SMT resources do not bind the complete block lifetime"
                    )
                if (
                    block_resources
                    and block_resources[-1]["boundary"]["interval_ns"][1] > first
                ):
                    raise ValueError("SMT resource intervals overlap")
                interval = (first, last)
                values = smt_resources.reconcile(
                    boundary,
                    external,
                    pin["sha256"],
                    plan["geometry"]["offers_per_block"],
                    resource_cpu_count,
                )
                if any(
                    scoped.get("peak_retained_bytes", 0)
                    > plan["geometry"]["memory_bytes"]
                    for scoped in values.values()
                ):
                    hard.add("retention exceeded the SMT memory bound")
                block_resources.append(
                    {
                        "capture_sha256": pin["sha256"],
                        "external_sha256": (
                            request.sha(request.canonical(external))
                            if external is not None
                            else None
                        ),
                        "boundary": boundary,
                        "values": values,
                    }
                )
            elif boundary is not None and progress_budget_ns is not None:
                raise ValueError("SMT block resource mode differs from the plan")

            if progress_budget_ns is not None:
                boundaries.append(interval)
                for row in block["offers"]:
                    kind = row["class"]
                    if (
                        row["type"] == "task"
                        and start <= row["scheduled_ns"] < end
                        and row["retired_ns"] - row["scheduled_ns"]
                        > progress_budget_ns[kind]
                    ):
                        hard.add(
                            f"{kind}: offer-to-retirement age exceeded the progress bound"
                        )
            duration += end - start
            for name, counts in smt_metrics._block_accounting(
                block, scorer, accounting, samples.append
            ).items():
                combined = classes[name]
                for field in SUM_FIELDS:
                    combined[field] += counts[field]
                age = counts["oldest_accepted_unfinished_ns"]
                if age is not None:
                    combined["oldest_accepted_unfinished_ns"] = max(
                        age, combined["oldest_accepted_unfinished_ns"] or 0
                    )
            del block, raw
        sentinel = object()
        if next(captured, sentinel) is not sentinel:
            raise ValueError("unexpected SMT capture block")

        for name, counts in classes.items():
            if samples.count(name) != counts["completed"]:
                raise ValueError("SMT arm completion sample count mismatch")
            timing = samples.ranks(name, budgeted=budgeted)
            timing.pop("scope")
            counts["score_tail_population"] = "offer_to_completion_ns"
            counts["exact_timing"] = {"offer_to_completion_ns": timing}
    return dict(
        format="successor-smt-whole-arm-observations-v1",
        status="diagnostic",
        authorizes_run=False,
        plan_sha256=plan_sha256,
        descriptor_sha256=descriptor_sha256,
        phase=plan["phase"],
        cell=plan["cell"],
        slot_id=plan["slot_id"],
        coordinate=plan["coordinate"],
        order=plan["order"],
        arm=plan["arm"],
        policy=plan["policy"],
        build=plan["build"],
        blocks=len(descriptor["blocks"]),
        duration_ns=duration,
        completion_boundary="retired_ns",
        verified_payloads=payloads,
        **({"block_resources": block_resources} if resource_mode is not None else {}),
        **(
            {"block_boundaries_ns": boundaries, "hard_failures": sorted(hard)}
            if progress_budget_ns is not None
            else {}
        ),
        **smt_metrics._population_report(
            scorer,
            classes,
            duration,
            len(descriptor["blocks"]),
            budgeted=budgeted,
        ),
    )
