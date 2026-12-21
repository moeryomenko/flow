import copy
import unittest

import real_intake
import request


class RealIntakeTests(unittest.TestCase):
    def setUp(self):
        attempt = {
            "family": "scan",
            "case": "warm",
            "load": "nominal",
            "slot_id": "p1",
            "order": "fixed-first",
            "arms": ["fixed", "candidate"],
            "descriptor_sha256": "a" * 64,
            "effective_block_sha256": ["b" * 64],
        }
        self.args = {
            "original": request.canonical(
                {"store_id": "store", "phase": "calibration", "attempts": [attempt]}
            ),
            "index": b"accepted index",
            "cells": [("scan", "warm", "nominal")],
            "primary_ordinals": {0},
            "descriptors": [
                request.canonical(
                    {
                        "attempts": [
                            dict(
                                attempt,
                                fixed_sha256="1" * 64,
                                candidate_sha256="2" * 64,
                            )
                        ]
                    }
                )
            ],
        }
        self.journal = {
            "format": "release-capture-journal-v1",
            "store_id": "store",
            "phase": "calibration",
            "request_sha256": request.sha(self.args["original"]),
            "evidence_index_sha256": request.sha(self.args["index"]),
            "attempts": [
                {
                    "ordinal": 0,
                    "family": "scan",
                    "case": "warm",
                    "load": "nominal",
                    "slot_id": "p1",
                    "arms": [
                        {
                            "arm": name,
                            "start_sequence": i * 2 + 1,
                            "finish_sequence": i * 2 + 2,
                            "effective_block_sha256": ["b" * 64],
                            "capture_sha256": str(i + 1) * 64,
                        }
                        for i, name in enumerate(attempt["arms"])
                    ],
                }
            ],
        }

    def verify(self, document):
        raw = request.canonical(document)
        return real_intake.verify_journal(raw, request.sha(raw), **self.args)

    def test_exact_capture_journal(self):
        self.assertEqual(self.verify(self.journal), set())

    def test_mismatched_phase_or_request(self):
        for field in ("format", "phase", "request_sha256", "evidence_index_sha256"):
            with self.subTest(field=field), self.assertRaises(ValueError):
                self.verify(dict(self.journal, **{field: "different"}))

    def test_wrong_slot_swapped_arms_and_incomplete_capture(self):
        changed = copy.deepcopy(self.journal)
        row = changed["attempts"][0]
        row["slot_id"] = "different"
        with self.assertRaises(ValueError):
            self.verify(changed)
        row["slot_id"] = "p1"
        row["arms"].reverse()
        with self.assertRaises(ValueError):
            self.verify(changed)
        row["arms"].pop()
        with self.assertRaises(real_intake.MissingEvidence):
            self.verify(changed)
