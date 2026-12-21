"""Verify an independently approved successor specification binding."""

from dataclasses import dataclass

import request


@dataclass(frozen=True)
class SpecBinding:
    v2_manifest_sha256: str
    v2_preflight_sha256: str
    frozen_spec_sha256: str
    spec_sha256: str


def validate(raw, expected_sha256, *, v2_manifest, v2_preflight, spec):
    """Bind exact snapshots; the expected binding pin is provisioned out of band."""
    if any(
        type(value) is not bytes for value in (raw, v2_manifest, v2_preflight, spec)
    ):
        raise ValueError("specification binding requires immutable bytes")
    if request.sha(raw) != request.digest(expected_sha256):
        raise ValueError("successor specification binding pin mismatch")
    document = request.fields(
        request.parse(raw),
        "format v2_manifest_sha256 v2_preflight_sha256 frozen_spec_sha256 spec_sha256",
    )
    frozen = request.parse(v2_manifest)
    if (
        document["format"] != "release-spec-binding-v1"
        or not isinstance(frozen, dict)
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
    )
