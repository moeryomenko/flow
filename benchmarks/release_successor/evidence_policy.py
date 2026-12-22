"""Independently pinned storage limits for the current release contract."""

from dataclasses import dataclass

import request

MAX_EVIDENCE_BYTES = 5_000_000_000
MAX_POLICY_BYTES = 1024 * 1024
PHASES = ("calibration", "held-out")
# The phase plan validators require these counts, including both held-out reserves.
_ARM_COUNTS = {"calibration": 12, "held-out": 36}


@dataclass(frozen=True)
class CaptureBudget:
    arm_bytes: int
    phase_bytes: int


def validate(raw, expected_sha256, cells):
    request.digest(expected_sha256)
    if (
        type(raw) is not bytes
        or not 0 < len(raw) <= MAX_POLICY_BYTES
        or request.sha(raw) != expected_sha256
    ):
        raise ValueError("release evidence policy pin mismatch")
    policy = request.fields(request.parse(raw), "format phases")
    phases = policy["phases"]
    if (
        policy["format"] != "release-evidence-policy-v1"
        or not isinstance(phases, list)
        or len(phases) != len(PHASES)
    ):
        raise ValueError("invalid release evidence policy")
    total = 0
    limits = {}
    for expected_phase, phase in zip(PHASES, phases, strict=True):
        request.fields(phase, "phase role_bytes external_bytes cells")
        if phase["phase"] != expected_phase or not isinstance(phase["cells"], list):
            raise ValueError("release evidence policy phase order mismatch")
        roles = request.natural(phase["role_bytes"])
        external = request.natural(phase["external_bytes"])
        cells_limits = {}
        for row in phase["cells"]:
            request.fields(row, "family case load arm_capture_bytes")
            cell = tuple(request.text(row[name]) for name in ("family", "case", "load"))
            if cell in cells_limits:
                raise ValueError("duplicate cell in release evidence policy")
            arm_bytes = request.natural(row["arm_capture_bytes"])
            if not arm_bytes:
                raise ValueError("missing positive release arm budget")
            cells_limits[cell] = CaptureBudget(
                arm_bytes, _ARM_COUNTS[expected_phase] * arm_bytes
            )
        if list(cells_limits) != cells:
            raise ValueError("release evidence policy cell coverage or order mismatch")
        if not roles or not external:
            raise ValueError("missing positive release evidence budget")
        total += (
            roles + external + sum(cap.phase_bytes for cap in cells_limits.values())
        )
        limits[expected_phase] = (roles, external, cells_limits)
    if total > MAX_EVIDENCE_BYTES:
        raise ValueError("release evidence budgets exceed 5 GB")
    return limits


def external_size(values, maximum):
    """Count external snapshots and canonical host records without copying them."""
    remaining = maximum

    def charge(amount):
        nonlocal remaining
        remaining -= amount
        if remaining < 0:
            raise ValueError("independent release inputs exceed phase byte budget")

    def visit(value):
        if type(value) is bytes:
            charge(len(value))
        elif isinstance(value, dict):
            charge(2 + 2 * len(value))
            for key, item in value.items():
                visit(key)
                visit(item)
        elif isinstance(value, (tuple, list)):
            charge(2 + len(value))
            for item in value:
                visit(item)
        else:
            charge(len(request.canonical(value)))

    for value in values:
        visit(value)
    return maximum - remaining


def require_capture_limits(cell_bindings, cells_limits):
    if not isinstance(cell_bindings, dict) or set(cell_bindings) != set(cells_limits):
        raise ValueError("release capture budget cell coverage mismatch")
    for key, ceiling in cells_limits.items():
        binding = cell_bindings[key]
        if (
            not isinstance(binding, dict)
            or any(
                type(binding.get(name)) is not int
                for name in ("max_capture_bytes", "max_total_bytes")
            )
            or not 0 < binding["max_capture_bytes"] <= ceiling.arm_bytes
            or not binding["max_capture_bytes"]
            <= binding["max_total_bytes"]
            <= ceiling.phase_bytes
        ):
            raise ValueError("release capture limits exceed the approved cell budget")
