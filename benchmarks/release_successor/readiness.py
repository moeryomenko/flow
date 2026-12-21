"""Offline successor readiness on an independently trusted inspection host."""

import argparse
import json

import real_intake
import request
from role_resolution import MissingRole
import scoring
import spec_binding


def _missing(value, message):
    if value is None:
        raise real_intake.MissingEvidence(message)
    return value


def _post_capture(
    resolver, config, metadata, cells, original_bytes, primary, build, now_ns
):
    pin = request.digest(
        _missing(config.get("request_sha256"), "original request pin required")
    )
    if request.sha(original_bytes) != pin:
        raise ValueError("operation-time request differs from the original pin")
    acceptance = {
        "trust_bytes": metadata["trust_bytes"],
        "expected_trust_sha256": metadata["expected_trust_sha256"],
        "expected_mode": "real",
        "expected_phase": metadata["expected_phase"],
        "now_ns": now_ns,
        "expected_original_request_sha256": pin,
        "expected_cells": cells,
    }
    original, manifest, _, _, _, index, descriptors = (
        resolver.validate_evidence_acceptance(**acceptance)
    )
    unused = real_intake.verify_journal(
        config.get("journal_bytes"),
        config.get("journal_sha256"),
        original=original,
        index=index,
        descriptors=descriptors,
        cells=cells,
        primary_ordinals=primary,
    )
    index_pin = request.sha(index)
    results = resolver.replay_accepted_cells(
        **acceptance,
        scorer=metadata["scorer"],
        build=build,
        artifact_scope=metadata["artifact_scope"],
        cell_bindings=_missing(
            config.get("cell_bindings"), "independent cell bindings required"
        ),
        expected_conditions_sha256=metadata["expected_conditions_sha256"],
        expected_lab_conditions_sha256=metadata["expected_lab_conditions_sha256"],
        trusted_custody_verifier=_missing(
            config.get("verify_custody"), "independent custody verifier required"
        ),
        population_audit=True,
        expected_evidence_index_sha256=index_pin,
    )
    outcomes = real_intake.audit_replay(
        request.parse(original),
        primary,
        unused,
        results,
        _missing(
            config.get("process_observations"),
            "independent process observations required",
        ),
    )
    return resolver.validate_report_bindings(
        matrix_sha256=_missing(
            config.get("matrix_sha256"), "independent matrix score pin required"
        ),
        manifest_sha256=request.sha(manifest),
        evidence_index_sha256=index_pin,
        expected_cells=cells,
        replay_reports={key: result["replay"] for key, result in results.items()},
        cell_outcomes=outcomes,
    )


def inspect(
    *,
    phase,
    scope,
    resolver,
    binding_raw,
    binding_sha256,
    v2_manifest,
    v2_preflight,
    spec,
    coverage,
    metadata,
    now_ns,
    verify_store,
    qualifications=None,
    post=None,
):
    """Return a phase-scoped report. No input here conveys permission to run.

    The trusted caller supplies the bounded role resolver; independent binding
    and trust pins; validated planner coverage; existing pre-capture metadata
    arguments; and a read-only store inspector. For held-out, supply one
    independent calibration evidence argument map per cell. For post-capture,
    supply the custodian's separately authenticated request pin and historical
    authority time, journal bytes and pin, and independently authenticated capture
    and process bindings. Callbacks and module objects must be supplied by the
    trusted inspection host and must not be loaded from the evidence transport.
    """
    report = {
        "format": "release-readiness-v3",
        "manifest_sha256": None,
        "phase": phase,
        "scope": scope,
        "authority_status": "not-checked",
        "score_status": "not-run",
        "status": "blocked",
        "reasons": [],
        "authorizes_run": False,
    }
    try:
        if (
            phase not in {"calibration", "held-out"}
            or scope not in {"pre-capture", "post-capture"}
            or (scope == "pre-capture" and post is not None)
        ):
            raise ValueError("invalid phase or scope")
        for value, label in (
            (resolver, "role map"),
            (binding_raw, "successor specification binding"),
            (binding_sha256, "binding pin"),
            (v2_manifest, "v2 manifest"),
            (v2_preflight, "v2 preflight"),
            (spec, "current specification"),
            (coverage, "independent coverage"),
            (metadata, "phase metadata"),
            (verify_store, "independent store verification"),
        ):
            _missing(value, f"missing {label}")
        if not callable(verify_store):
            raise ValueError("invalid store verifier")
        binding = spec_binding.validate(
            binding_raw,
            binding_sha256,
            v2_manifest=v2_manifest,
            v2_preflight=v2_preflight,
            spec=spec,
        )
        checked = scoring.aggregate_comparisons(coverage, {})["families"]
        missing_families = [
            row["family"] for row in checked if row["reasons"] or not row["cells"]
        ]
        if missing_families:
            raise real_intake.MissingEvidence(
                "incomplete release geometry: " + ", ".join(missing_families)
            )
        cells = [
            tuple(entry[name] for name in ("family", "case", "load"))
            for family in checked
            for entry in family["cells"]
        ]
        metadata = dict(metadata)
        operation_time = now_ns
        if scope == "post-capture":
            post = _missing(post, "post-capture evidence required")
            if not isinstance(post, dict):
                raise ValueError("invalid post-capture inputs")
            operation_time = _missing(
                post.get("operation_time_ns"), "operation-time admission required"
            )
        metadata.update(
            expected_phase=phase,
            expected_cells=cells,
            now_ns=operation_time,
            binding=binding,
            scope=scope,
        )
        original_bytes, primary, build = resolver.validate_pre_capture_metadata(
            **metadata
        )
        record = request.parse(original_bytes)
        manifest_pin = record["manifest_sha256"]
        report["manifest_sha256"] = manifest_pin
        report["authority_status"] = "verified"
        store_state = verify_store(
            store_id=record["store_id"],
            phase=phase,
            scope=scope,
            request_sha256=request.sha(original_bytes),
            reservation_sha256=record["reservation_sha256"],
            authority_time_ns=operation_time,
        )
        if store_state is not True:
            raise real_intake.MissingEvidence(
                "independent store readiness not established"
            )
        if phase == "held-out":
            qualifications = _missing(
                qualifications, "held-out qualification evidence required"
            )
            if set(qualifications) != set(cells):
                raise real_intake.MissingEvidence(
                    "held-out qualification coverage incomplete"
                )
            manifest = resolver.read("phase-manifest", manifest_pin)
            for cell in cells:
                resolver.validate_qualification(
                    **qualifications[cell],
                    trust_bytes=metadata["trust_bytes"],
                    expected_trust_sha256=metadata["expected_trust_sha256"],
                    expected_mode="real",
                    now_ns=operation_time,
                    heldout_manifest_bytes=manifest,
                    v2_manifest_bytes=v2_manifest,
                    expected_cells=cells,
                    cell_identity=cell,
                    verified_artifact_scope=metadata["artifact_scope"],
                    scorer=metadata["scorer"],
                    independent_build=build,
                    binding=binding,
                    require_v4=True,
                )
        if scope == "post-capture":
            matrix = _post_capture(
                resolver, post, metadata, cells, original_bytes, primary, build, now_ns
            )
            report["score_status"] = matrix["status"]
            if matrix["status"] != "pass":
                report["reasons"].append("replayed matrix " + matrix["status"])
                return report
        report["status"] = "ready"
    except (real_intake.MissingEvidence, MissingRole, FileNotFoundError) as error:
        report["reasons"].append(str(error))
    except (ValueError, KeyError, TypeError, OSError) as error:
        report["status"] = "invalid"
        report["reasons"].append(str(error))
    return report


def main(argv=None, *, trusted_inputs=None):
    """CLI front end for a host-provisioned Python runner, or a blocked probe."""
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    parser.add_argument(
        "--phase", choices=("calibration", "held-out"), required=True, action="append"
    )
    parser.add_argument(
        "--scope",
        choices=("pre-capture", "post-capture"),
        required=True,
        action="append",
    )
    args = parser.parse_args(argv)
    if len(args.phase) != 1 or len(args.scope) != 1:
        parser.error("select exactly one phase and scope")
    defaults = dict.fromkeys(
        (
            "resolver",
            "binding_raw",
            "binding_sha256",
            "v2_manifest",
            "v2_preflight",
            "spec",
            "coverage",
            "metadata",
            "now_ns",
            "verify_store",
        )
    )
    report = inspect(
        **(defaults | (trusted_inputs or {})), phase=args.phase[0], scope=args.scope[0]
    )
    print(json.dumps(report, indent=2))
    return {"ready": 0, "blocked": 2, "invalid": 1}[report["status"]]


if __name__ == "__main__":
    raise SystemExit(main())
