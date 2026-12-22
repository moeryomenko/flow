"""Derive offline SMT cells from an explicitly pinned named-lab profile."""

import request
import smt_block
import smt_payload
import smt_schedule


LOADS = ("nominal", "near-knee", "overload")
RATE = "offered_per_core_per_second"
GEOMETRY_FIELDS = (
    "blocks drain_ns quiescence_ns file_bytes record_bytes memory_bytes scratch_bytes"
)
MAX_PROFILE_BYTES = 64 * 1024


def _placement(lab, controls):
    cpus = lab["logical_cpus"]
    primary, peer, producer, helper = (
        request.natural(cpus[role])
        for role in ("foreground", "sibling", "producer", "producer_sibling")
    )
    if (
        len({primary, peer, producer, helper}) != 4
        or controls["cores"] != [dict(primary=primary, peer=peer, auxiliary_cpu=helper)]
        or controls["coordinator"] != producer
        or controls["coordinator_shared"] is not False
        or controls["background_mib_per_second"] != 0
        or controls["background_cpu"] != -1
    ):
        raise ValueError("SMT profile placement differs from the frozen lab pair")
    return [primary]


def derive(profile_bytes, profile_sha256, v2_manifest_bytes):
    """Return ordered scalar sibling geometries before either phase is captured.

    The trusted host supplies the exact profile pin outside the evidence bundle.
    The profile binds the frozen manifest and explicitly supplies all three
    loads. Derived class counts describe scheduled offers. The caller still
    needs verified class and metric mappings and qualified observations.
    """
    request.digest(profile_sha256)
    if (
        type(profile_bytes) is not bytes
        or not 0 < len(profile_bytes) <= MAX_PROFILE_BYTES
        or request.sha(profile_bytes) != profile_sha256
    ):
        raise ValueError("SMT profile pin or size mismatch")
    profile = request.fields(
        request.parse(profile_bytes),
        "format v2_manifest_sha256 controls contrast geometry rates",
    )
    if profile["format"] != "successor-smt-profile-v1":
        raise ValueError("invalid SMT profile format")
    if type(v2_manifest_bytes) is not bytes or request.sha(
        v2_manifest_bytes
    ) != request.digest(profile["v2_manifest_sha256"]):
        raise ValueError("SMT profile v2 manifest pin mismatch")

    try:
        manifest = request.parse(v2_manifest_bytes)
        if not isinstance(manifest, dict) or manifest.get("version") != 2:
            raise ValueError("invalid frozen v2 manifest")
        families = [
            row for row in manifest["workloads"] if row["family"] == "saturated-smt"
        ]
        if len(families) != 1:
            raise ValueError("missing or duplicate frozen saturated-smt family")
        lab = manifest["lab"]
        controls = profile["controls"]
        if type(controls) is not dict or set(controls) != smt_block.FIELDS - {RATE}:
            raise ValueError("invalid common SMT controls")
        if controls["offer_deadline_ns"] != request.natural(families[0]["deadline_ns"]):
            raise ValueError("SMT profile deadline differs from the frozen manifest")
        contrast = request.fields(profile["contrast"], "fixed candidate")
        if {contrast["fixed"], contrast["candidate"]} != {
            "fixed1",
            "fixed2",
        } or controls["policy"] != contrast["fixed"]:
            raise ValueError("invalid SMT profile policy contrast")

        rates = request.fields(profile["rates"], " ".join(LOADS))
        ordered_rates = [request.natural(rates[load]) for load in LOADS]
        if not 0 < ordered_rates[0] < ordered_rates[1] < ordered_rates[2]:
            raise ValueError("SMT offered rates must increase across the three loads")
        geometry = request.fields(profile["geometry"], GEOMETRY_FIELDS)
        if (
            any(request.natural(value) == 0 for value in geometry.values())
            or max(geometry["file_bytes"], geometry["record_bytes"])
            > smt_block.MAX_BYTES
            or geometry["memory_bytes"] > request.natural(lab["memory_max_bytes"])
            or geometry["scratch_bytes"] > request.natural(lab["scratch_max_bytes"])
        ):
            raise ValueError("invalid SMT geometry bounds")

        placement = _placement(lab, controls)
        cells = []
        for load, rate in zip(LOADS, ordered_rates, strict=True):
            block = controls | {RATE: rate}
            schedule = smt_payload.project(block)["schedule"]
            block["cores"] = schedule["cores"]
            if not schedule["warmup_ns"]:
                raise ValueError("SMT warmup must be positive for successor geometry")
            offers = smt_schedule.measurement_offers(schedule)
            if set(offers) != {"ts", "ves"}:
                raise ValueError(f"{load}: both SMT classes need in-window offers")
            cells.append(
                dict(
                    cell=["saturated-smt", "scalar-integer/siblings", load],
                    controls=block,
                    geometry=dict(
                        geometry,
                        warmup_ns=schedule["warmup_ns"],
                        measurement_ns=schedule["measurement_ns"],
                        placement=placement.copy(),
                        offers_per_block=offers,
                    ),
                )
            )
    except (KeyError, TypeError) as error:
        raise ValueError("malformed SMT profile or frozen lab") from error

    return dict(
        format="successor-smt-cells-v1",
        profile_sha256=profile_sha256,
        v2_manifest_sha256=profile["v2_manifest_sha256"],
        contrast=contrast,
        status="planned-unqualified",
        authorizes_run=False,
        cells=cells,
    )
