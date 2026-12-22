import unittest
from pathlib import Path

import native_geometry
import request
import smt_arm
import smt_profile
from test_smt_block import fixture


def example(v2):
    """Test profile with explicit rates. It has no operating-point claim."""
    _, controls = fixture()
    del controls[smt_profile.RATE]
    controls.update(warmup_ns=1_000_000_000, ves_percent=50)
    return dict(
        format="successor-smt-profile-v1",
        v2_manifest_sha256=request.sha(v2),
        rates=dict(zip(smt_profile.LOADS, (8, 16, 32))),
        controls=controls,
        contrast=dict(fixed="fixed1", candidate="fixed2"),
        geometry=dict(
            blocks=1,
            drain_ns=1,
            quiescence_ns=1,
            file_bytes=10000,
            record_bytes=10000,
            memory_bytes=10000,
            scratch_bytes=10000,
        ),
    )


class SMTProfileTests(unittest.TestCase):
    def setUp(self):
        self.v2 = (
            Path(__file__).resolve().parents[1] / "release-manifest.json"
        ).read_bytes()
        self.profile = example(self.v2)

    def derive(self):
        raw = request.canonical(self.profile)
        return smt_profile.derive(raw, request.sha(raw), self.v2)

    def test_cells_match_native_schedule_and_geometry_for_both_phases(self):
        cells = self.derive()
        self.assertEqual(cells["status"], "planned-unqualified")
        self.assertFalse(cells["authorizes_run"])
        self.assertEqual(
            [row["cell"] for row in cells["cells"]],
            [
                ["saturated-smt", "scalar-integer/siblings", load]
                for load in smt_profile.LOADS
            ],
        )
        for row, count in zip(cells["cells"], (4, 8, 16), strict=True):
            geometry = row["geometry"]
            self.assertEqual(geometry["offers_per_block"], {"ts": count, "ves": count})
            self.assertEqual(geometry["placement"], [0])
            self.assertEqual(row["controls"]["offer_deadline_ns"], 4_000_000)
            for phase, slots in (("calibration", 6), ("held-out", 18)):
                with self.subTest(cell=row["cell"], phase=phase):
                    plan = dict(
                        version=1,
                        phase=phase,
                        cell=row["cell"],
                        geometry=geometry,
                        slots=[
                            dict(
                                id=f"test-{n}",
                                coordinate=n,
                                order=(
                                    "fixed-first" if n % 2 == 0 else "candidate-first"
                                ),
                                blocks=[
                                    {"controls": dict(row["controls"], steps=25 + n)}
                                ],
                            )
                            for n in range(slots)
                        ],
                    )
                    limits = dict(
                        blocks=slots,
                        offers=2 * count * slots,
                        duration_ns=2_000_000_002 * slots,
                        file_bytes=10000 * slots,
                        record_bytes=10000 * slots,
                        memory_bytes=10000,
                        scratch_bytes=10000,
                    )
                    self.assertEqual(
                        len(
                            native_geometry.validate_plan(
                                plan, limits, smt_arm._project
                            )
                        ),
                        slots,
                    )

    def test_pin_mismatches_reject_even_valid_json(self):
        raw = request.canonical(self.profile)
        with self.assertRaisesRegex(ValueError, "profile pin"):
            smt_profile.derive(raw + b" ", request.sha(raw), self.v2)
        with self.assertRaisesRegex(ValueError, "v2 manifest pin"):
            smt_profile.derive(raw, request.sha(raw), self.v2 + b" ")

    def test_rejects_missing_or_inconsistent_profile_inputs(self):
        for change, reason in (
            (lambda p: p["rates"].pop("near-knee"), "unexpected fields"),
            (lambda p: p["rates"].update(overload=16), "rates must increase"),
            (lambda p: p["rates"].update(overload=100001), "schedule geometry"),
            (lambda p: p["controls"].update(offer_deadline_ns=10_000_000), "deadline"),
            (lambda p: p["controls"].update(ves_percent=0), "both SMT classes"),
            (lambda p: p["controls"]["cores"][0].update(peer=1), "placement"),
            (lambda p: p["controls"].update(warmup_ns=0), "warmup"),
            (lambda p: p["contrast"].update(candidate="adaptive"), "contrast"),
            (lambda p: p["geometry"].update(blocks=0), "geometry bounds"),
        ):
            with self.subTest(reason=reason), self.assertRaisesRegex(
                ValueError, reason
            ):
                self.profile = example(self.v2)
                change(self.profile)
                self.derive()
