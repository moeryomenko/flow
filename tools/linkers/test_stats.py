"""Offline unit tests. Numerical inputs are deliberately synthetic."""
import csv
import itertools
import json
from pathlib import Path
import tempfile
import unittest

from linkstats import schedule, summarize, write_summary


PAIRS = [f"{cc}-{ld}" for cc in ("gcc", "clang") for ld in ("bfd", "mold", "wild")]


def samples(pair, times):
    return [dict(case="fixture", pair=pair, round=i, wall_ms=t, cpu_ms=2 * t,
                 rss_kib=i + 10, bytes=123, extra="ignored") for i, t in enumerate(times)]


class ScheduleTests(unittest.TestCase):
    def test_subsets(self):
        for size in range(1, 7):
            for subset in itertools.combinations(PAIRS, size):
                order = schedule(list(subset), 7, 42)
                self.assertEqual(order, schedule(list(subset), 7, 42))
                self.assertEqual(len(order), 7)
                for row in order:
                    self.assertCountEqual(row, subset)
                if len({s.split("-")[0] for s in subset}) == 2:
                    for left, right in zip(order, order[1:]):
                        self.assertNotEqual(left[0].split("-")[0], right[0].split("-")[0])

    def test_balanced_slots_and_permutations(self):
        for cc in ("gcc-", "clang-"):
            orders = [tuple(x for x in rnd if x.startswith(cc))
                      for rnd in schedule(PAIRS, 12, 123)]
            for pos in range(0, 12, 3):
                for slot in zip(*orders[pos:pos + 3]):
                    self.assertEqual(len(set(slot)), 3)
            for pos in (0, 6):
                self.assertEqual(len(set(orders[pos:pos + 6])), 6)
        self.assertEqual(schedule(["gcc-bfd"], 0, 1), [])

    def test_reject_bad_design(self):
        for pairs in ([], ["gcc-bfd"] * 2, ["cc-mold"], ["gcc-lld"]):
            with self.assertRaises(ValueError):
                schedule(pairs, 3, 42)
        for n in (False, 1.1, -1):
            with self.assertRaises(ValueError):
                schedule(PAIRS, n, 42)


class SummaryTests(unittest.TestCase):
    def test_reject_corrupt_samples(self):
        rows = samples("gcc-bfd", [1])
        for bad in ([], rows * 2, samples("clang-bfd", [1])):
            with self.assertRaises(ValueError):
                summarize(bad, ["gcc-bfd"], {"fixture": 1}, 5)
        for key, invalid in {"case": ["other", ""], "round": [-1, 1, True],
                             "wall_ms": [0, -1, None, float("nan"), "2.0"],
                             "cpu_ms": [float("inf"), -0.5], "rss_kib": [0, 1.2],
                             "bytes": [0, True, None]}.items():
            for value in invalid:
                with self.assertRaises(ValueError):
                    summarize([{**rows[0], key: value}], ["gcc-bfd"], {"fixture": 1}, 5)

    def test_nearest_rank_mad_and_matched_bootstrap(self):
        times = list(range(1, 21))
        data = samples("gcc-bfd", times) + samples("gcc-mold", [t / 2 for t in times])
        result = summarize(data, PAIRS[:2], {"fixture": 20}, 123)
        self.assertEqual(result, summarize(data[::-1], PAIRS[:2], {"fixture": 20}, 123))
        baseline, other = result
        self.assertEqual(baseline["wall_p50_ms"], 10.5)
        self.assertEqual(baseline["wall_p95_ms"], 19)
        self.assertEqual(baseline["wall_mad_ms"], 5)
        self.assertEqual(baseline["cpu_p50_ms"], 21)
        self.assertEqual(baseline["rss_p50_kib"], 19.5)
        self.assertEqual(baseline["rss_max_kib"], 29)
        self.assertEqual(baseline["bytes_p50"], 123)
        for field in ("speedup_vs_bfd", "speedup_ci95_low", "speedup_ci95_high"):
            self.assertEqual(baseline[field], 1)
            self.assertEqual(other[field], 2)

    def test_ratio_of_matching_rounds_within_compiler(self):
        data = (samples("clang-bfd", [11, 12, 13]) + samples("gcc-bfd", [10, 4, 30]) +
                samples("gcc-wild", [5, 8, 10]))
        row = summarize(data, ["gcc-bfd", "clang-bfd", "gcc-wild"], {"fixture": 3}, 4)[2]
        self.assertEqual(row["speedup_vs_bfd"], 2)
        self.assertIsNone(row["speedup_ci95_low"])
        self.assertIsNone(row["speedup_ci95_high"])

    def test_label_and_missing_baseline(self):
        result = summarize(samples("clang-wild", [0.125]), ["clang-wild"], {"fixture": 1}, 7)
        self.assertIsNone(result[0]["speedup_vs_bfd"])
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp)
            label = "SMOKE, fixture"
            write_summary(out, result, label)
            self.assertIn(label, (out / "report.md").read_text(encoding="utf-8"))
            parsed = json.loads((out / "summary.json").read_text(encoding="utf-8"))
            self.assertEqual(parsed, [dict(label=label, **result[0])])
            with (out / "summary.csv").open(newline="", encoding="utf-8") as stream:
                row, = csv.DictReader(stream)
            self.assertEqual(row["label"], label)
            self.assertEqual(row["speedup_vs_bfd"], "")


if __name__ == "__main__":
    unittest.main()
