"""Reconcile pinned scalar SMT observations with the frozen metric registry."""

import metric_registry
import smt_block
import smt_payload


CLASSES = ("ts", "ves")
CUTOFF_METRICS = (
    "rejection",
    "deadline_failure",
    "unfinished",
    "oldest_age_ns",
    "goodput",
)
POPULATION_COUNTS = (
    "offered",
    "submitted",
    "never_submitted",
    "rejected",
    "due",
    "completed",
    "on_time",
    "unfinished",
    "accepted",
)


def _normalized_offer(accounting, row, start, end, deadline_ns):
    offer = row["scheduled_ns"] - start
    expected = accounting.Offer(row["class"], offer, offer + deadline_ns)
    if row["type"] == "task":
        # A dispatch also proves acceptance if publication confirmation arrives late.
        accepted = min(row["accepted_ns"], row["dispatched_ns"])
        retired = row["retired_ns"] - start
        observed = accounting.Observation(
            submit=row["submitted_ns"] - start,
            accept=accepted - start,
            outcome="success",
            terminal=retired,
            retired=retired,
            admission_known=accepted <= end,
        )
    elif row["disposition"] == "publication_rejected":
        observed = accounting.Observation(
            submit=row["attempted_ns"] - start,
            outcome="rejected",
            terminal=row["decided_ns"] - start,
        )
    else:
        # The block audit has already checked the known pre-publication dispositions.
        observed = accounting.Observation()
    return expected, observed


def _block_accounting(block, scorer, accounting, completion_sample=None):
    start, end = block["measurement_window_ns"]
    duration = end - start
    deadline = block["controls"]["offer_deadline_ns"]
    groups = {name: [] for name in CLASSES}
    for row in block["offers"]:
        if start <= row["scheduled_ns"] < end:
            groups[row["class"]].append(
                _normalized_offer(accounting, row, start, end, deadline)
            )

    classes = {}
    for name, rows in groups.items():
        metrics = accounting.summarize(rows, duration)
        unknown = sum(not event.admission_known for _, event in rows)
        timing = metrics["offer_to_completion_ns"]
        counts = {field: metrics[field] for field in POPULATION_COUNTS}
        if completion_sample is not None:
            for offer, event in rows:
                if event.outcome == "success" and event.terminal <= duration:
                    completion_sample(name, event.terminal - offer.arrival)
        counts.update(
            deadline_failures=metrics["all_offer_deadline_failures"],
            oldest_accepted_unfinished_ns=metrics["unfinished_age_ns"]["max"],
            cutoff_admission_unknown=unknown,
            offers_without_deadline=0,
            score_tail_population="offer_to_completion_ns",
            exact_timing={
                "offer_to_completion_ns": {
                    "n": timing["n"],
                    **{
                        key: timing[key] if timing["n"] >= floor else None
                        for key, floor in scorer.TAIL_FLOORS.items()
                    },
                }
            },
        )
        classes[name] = counts
    return classes


def _population_report(scorer, classes, duration, block_count, *, budgeted=False):
    metric_observations, quality = {}, []
    for name, counts in classes.items():
        metric_observations[name] = {
            metric: (
                "unavailable"
                if counts["cutoff_admission_unknown"]
                and metric in ("unfinished", "oldest_age_ns")
                else "observed"
            )
            for metric in CUTOFF_METRICS
        }
        if counts["never_submitted"]:
            quality.append(f"{name}: offers never submitted")
        if counts["cutoff_admission_unknown"]:
            quality.append(f"{name}: acceptance at cutoff unavailable")

    # This internal shape records matching one trace, not a paired replay.
    observation_input = {
        "matched": True,
        "audit": {"duration_ns": duration, "uncaptured_offers": 0, "classes": classes},
        "metric_observations": metric_observations,
    }
    entries = metric_registry._requirements(
        scorer, "saturated-smt", CLASSES, budgeted=budgeted
    )
    observations = metric_registry.normalize_native_observations(
        entries, observation_input, block_count=block_count
    )
    problems = metric_registry.validate_observations(entries, observations)
    return dict(
        classes=classes,
        observations=observations,
        population_complete=not problems,
        observation_problems=problems,
        capture_quality_problems=quality,
    )


def inspect(raw, trace_sha256, controls, *, approved_policies, scorer, accounting):
    """Audit one block and compare its observed populations to frozen requirements.

    The host independently pins the controls and trace. scorer and accounting
    are the trusted frozen score and captures modules. This diagnostic uses
    the retirement callback as the SMT completion boundary and applies the
    frozen cutoff to completed work. It does not create a native score plan
    or attest custody, resource boundaries, or release eligibility.
    """
    block = smt_block.verified_block(raw, trace_sha256, controls, approved_policies)
    payload = smt_payload.verify(block)
    start, end = block["measurement_window_ns"]
    duration = end - start
    classes = _block_accounting(block, scorer, accounting)
    return dict(
        format="successor-smt-metric-observations-v1",
        status="diagnostic",
        authorizes_run=False,
        trace_sha256=trace_sha256,
        policy=block["controls"]["policy"],
        duration_ns=duration,
        completion_boundary="retired_ns",
        verified_payloads=payload["checked"],
        **_population_report(scorer, classes, duration, block_count=1),
    )
