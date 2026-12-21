"""Read-only checks for an independently pinned real capture journal."""

import request
import scoring


class MissingEvidence(ValueError):
    """A required observation is absent."""


def verify_journal(
    raw, expected_sha256, *, original, index, descriptors, cells, primary_ordinals
):
    """Match a trusted journal snapshot to the authorized and accepted snapshots.

    The pin and journal origin are authenticated by the independent custodian.
    The caller obtains the request and index through the existing real-mode
    authority checks. This function neither opens nor mutates a custody store.
    """
    if raw is None:
        raise MissingEvidence("independently pinned capture journal required")
    if type(raw) is not bytes or request.sha(raw) != request.digest(expected_sha256):
        raise ValueError("capture journal pin mismatch")
    journal = request.fields(
        request.parse(raw),
        "format store_id phase request_sha256 evidence_index_sha256 attempts",
    )
    authorized = request.parse(original)
    if (
        journal["format"] != "release-capture-journal-v1"
        or journal["store_id"] != authorized["store_id"]
        or journal["phase"] != authorized["phase"]
        or journal["request_sha256"] != request.sha(original)
        or journal["evidence_index_sha256"] != request.sha(index)
    ):
        raise ValueError("capture journal identity mismatch")
    attempts = authorized["attempts"]
    rows = journal["attempts"]
    if not isinstance(rows, list) or not isinstance(attempts, list):
        raise ValueError("invalid journal attempts")
    if len(rows) < len(attempts):
        raise MissingEvidence("incomplete capture journal")
    if (
        len(rows) != len(attempts)
        or not primary_ordinals
        or any(
            type(i) is not int or not 0 <= i < len(attempts) for i in primary_ordinals
        )
    ):
        raise ValueError("journal attempt coverage mismatch")

    observed = {}
    for cell, descriptor in zip(cells, descriptors, strict=True):
        for attempt in request.parse(descriptor)["attempts"]:
            key = (*cell, attempt["slot_id"])
            if key in observed:
                raise ValueError("duplicate accepted attempt")
            observed[key] = attempt

    captures, unused = set(), set()
    previous_finish = 0
    for ordinal, (row, attempt) in enumerate(zip(rows, attempts, strict=True)):
        request.fields(row, "ordinal family case load slot_id arms")
        key = tuple(attempt[name] for name in ("family", "case", "load", "slot_id"))
        if (
            type(row["ordinal"]) is not int
            or row["ordinal"] != ordinal
            or tuple(row[name] for name in ("family", "case", "load", "slot_id")) != key
            or not isinstance(row["arms"], list)
        ):
            raise ValueError("journal attempt identity or order mismatch")
        accepted = observed.pop(key, None)
        if accepted is None:
            raise MissingEvidence("accepted attempt is absent")
        if any(
            accepted[name] != attempt[name] for name in ("order", "descriptor_sha256")
        ):
            raise ValueError("accepted attempt differs from request")
        if not row["arms"] and ordinal not in primary_ordinals:
            if any(accepted[arm + "_sha256"] is not None for arm in attempt["arms"]):
                raise ValueError("accepted capture for unused reserve")
            unused.add((key[:3], key[3]))
            continue
        if len(row["arms"]) < 2:
            raise MissingEvidence("incomplete arm history")
        for name, arm in zip(attempt["arms"], row["arms"], strict=True):
            request.fields(
                arm,
                "arm start_sequence finish_sequence effective_block_sha256 capture_sha256",
            )
            pin = arm["capture_sha256"]
            if pin is None:
                raise MissingEvidence("missing arm capture")
            request.digest(pin)
            start, finish = arm["start_sequence"], arm["finish_sequence"]
            if (
                arm["arm"] != name
                or pin != accepted[name + "_sha256"]
                or pin in captures
                or arm["effective_block_sha256"] != attempt["effective_block_sha256"]
                or type(start) is not int
                or type(finish) is not int
                or not previous_finish < start < finish
            ):
                raise ValueError("journal arm identity, sequencing or capture mismatch")
            previous_finish = finish
            captures.add(pin)
    if observed:
        raise ValueError("accepted attempts outside original request")
    return unused


def audit_replay(record, primary_ordinals, unused, results, process_observations):
    """Derive matrix outcomes from replay and independently observed lifetimes."""
    expected, audits = [], []
    for ordinal, attempt in enumerate(record["attempts"]):
        cell = tuple(attempt[name] for name in ("family", "case", "load"))
        slot = attempt["slot_id"]
        expected.append(
            (cell, slot, "primary" if ordinal in primary_ordinals else "reserve")
        )
        if (cell, slot) in unused:
            continue
        replay = results[cell]["replay"]
        matches = [
            pair
            for group in ("primary", "reserve")
            for pair in replay[group]
            if pair["id"] == slot
        ]
        if len(matches) != 1:
            raise ValueError("replayed attempt differs from request")
        audits.append(
            (
                cell,
                slot,
                matches[0],
                attempt["effective_block_sha256"],
                process_observations.get((cell, slot)),
            )
        )
    if set(process_observations) - {(cell, slot) for cell, slot, *_ in audits}:
        raise ValueError("unexpected process observations")
    independence = scoring.check_matrix_independence(audits, expected, unused)
    outcomes = {}
    for key, result in results.items():
        replay, population = result["replay"], result["population_audit"]
        status = replay["status"]
        if status not in {"pass", "fail", "inconclusive"}:
            raise ValueError("unknown replay outcome")
        reasons = list(independence)
        if not population["population_complete"]:
            reasons.append("incomplete required metric populations")
        if population["hard_failures"]:
            status = "fail"
            reasons.append("matched native hard failure")
        elif status == "fail":
            reasons.append("frozen score failed")
        elif reasons or status == "inconclusive":
            status = "inconclusive"
            if not reasons:
                reasons.append("frozen score inconclusive")
        outcomes[key] = {"status": status, "reasons": reasons}
    return outcomes
