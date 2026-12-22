"""Verify an independently approved successor specification binding."""

from dataclasses import dataclass

import request


@dataclass(frozen=True)
class SpecBinding:
    v2_manifest_sha256: str
    v2_preflight_sha256: str
    frozen_spec_sha256: str
    spec_sha256: str
    evidence_policy_sha256: str | None = None


def validate(raw, expected_sha256, *, v2_manifest, v2_preflight, spec):
    """Bind exact snapshots; the expected binding pin is provisioned out of band."""
    if any(
        type(value) is not bytes for value in (raw, v2_manifest, v2_preflight, spec)
    ):
        raise ValueError("specification binding requires immutable bytes")
    if request.sha(raw) != request.digest(expected_sha256):
        raise ValueError("successor specification binding pin mismatch")
    document = request.parse(raw)
    fields = (
        "format v2_manifest_sha256 v2_preflight_sha256 frozen_spec_sha256 spec_sha256"
    )
    version = document.get("format") if isinstance(document, dict) else None
    policy_pin = None
    if version == "release-spec-binding-v2":
        request.fields(document, fields + " evidence_policy_sha256")
        policy_pin = request.digest(document["evidence_policy_sha256"])
    elif version == "release-spec-binding-v1":
        request.fields(document, fields)
    else:
        raise ValueError("unknown successor specification binding format")
    frozen = request.parse(v2_manifest)
    if (
        not isinstance(frozen, dict)
        or document["v2_manifest_sha256"] != request.sha(v2_manifest)
        or document["v2_preflight_sha256"] != request.sha(v2_preflight)
        or request.digest(document["frozen_spec_sha256"]) != frozen.get("spec_sha256")
        or document["spec_sha256"] != request.sha(spec)
    ):
        raise ValueError("successor specification inputs mismatch")
    return SpecBinding(
        document["v2_manifest_sha256"],
        document["v2_preflight_sha256"],
        document["frozen_spec_sha256"],
        document["spec_sha256"],
        policy_pin,
    )
