"""Offline matrix and ratio contracts. Numbers in this file are test fixtures."""
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

import benchmark as bench
import profiles as pf


class Plan(unittest.TestCase):
    def plan(self, *args):
        return bench.design(bench.parse(["--out", "new", *args]))

    def test_all_60_cells(self):
        plan = self.plan("--profile", "all")
        cells = plan["cells"]
        self.assertEqual(len(cells), 60)
        self.assertEqual(len({(v["pair"], v["profile"]) for v in cells}), 60)
        self.assertEqual(sum(bool(x["lto"] and x["sanitizer"]) for x in cells), 27)
        self.assertEqual([plan[k] for k in ("measured", "warmups", "fresh_trees")], [3960, 300, 420])
        for family, modes in [("gcc", (None, "lto")), ("clang", (None, "thin-lto", "full-lto"))]:
            for ld in ("bfd", "mold", "wild"):
                rows = [r for r in cells if r["pair"] == family + "-" + ld]
                expected = {(m, san) for m in modes for san in (None, "asan", "ubsan", "tsan")}
                self.assertEqual({(r["lto"], r["sanitizer"]) for r in rows}, expected)
                for r in rows:
                    flags = bench.driver_flags(r["profile"], family)
                    self.assertEqual("-fno-lto" in flags, r["lto"] is None)
                    self.assertEqual([x for x in flags if x != "-fno-lto"], r["flags"])

    def test_alias_and_selected_compiler(self):
        old = self.plan("--profile", "lto")["cells"]
        self.assertEqual({(r["pair"].split("-")[0], r["profile"]) for r in old},
                         {("gcc", "lto"), ("clang", "thin-lto")})
        for profile in ("thin-lto-tsan", "full-lto-asan", "lto-ubsan"):
            plan = self.plan("--profile", profile, "--suite", "stress", "--runs", "5")
            self.assertEqual([plan[k] for k in ("measured", "warmups", "fresh_trees")], [15, 6, 0])
            self.assertEqual({r["profile"] for r in plan["cells"]}, {profile})
        with self.assertRaises(SystemExit):
            self.plan("--smoke", "--pairs", "gcc-bfd", "--profile", "thin-lto-tsan")
        with self.assertRaises(SystemExit):
            self.plan("--profile", "lto-tsan", "--pairs", "gcc-bfd")
        small = self.plan("--smoke", "--profile", "all", "--pairs", "gcc-bfd")
        self.assertEqual(len(small["cells"]), 8)

    def test_dry_plan_never_times_or_claims_completion(self):
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / "p"
            args = bench.parse(["--plan-only", "--profile", "all", "--out", str(out)])
            with patch.object(bench, "parse", return_value=args), patch("builtins.print"), \
                    patch.object(bench, "run_profile") as run:
                bench.main()
                run.assert_not_called()
                self.assertEqual(json.loads((out / "design.json").read_text())["status"], "plan-only")
                self.assertFalse((out / "matrix.json").exists())
                with self.assertRaises(SystemExit):
                    bench.main()


class Comparison(unittest.TestCase):
    def test_contrasts_hold_pair_case_and_sanitizer_fixed(self):
        def row(p, wall, pair="clang-wild", case="flow-relink", n=30):
            return dict(profile=p, pair=pair, case=case, wall_p50_ms=wall, n=n)
        rows = [row("base", 10), row("asan", 20), row("thin-lto", 30), row("full-lto", 40),
                row("thin-lto-asan", 50), row("full-lto-asan", 100), row("thin-lto-ubsan", 999),
                row("full-lto-asan", 1, pair="clang-bfd"), row("full-lto-asan", 2, case="flow-clean"),
                row("full-lto-ubsan", 88, n=6)]
        bench.contrasts(rows)
        full = rows[5]
        self.assertEqual([full[k] for k in ("profile_over_base", "lto_over_native",
                                            "san_over_plain", "full_over_thin")], [10, 5, 2.5, 2])
        self.assertIsNone(rows[4]["full_over_thin"])
        for v in rows[7:]:
            self.assertIsNone(v["full_over_thin"])
        with self.assertRaises(SystemExit):
            bench.contrasts([*rows, rows[0]])

    def fixture(self, root, profile, wall, rev="a"):
        path = root / "gcc" / profile
        path.mkdir(parents=True)
        args = dict(profile=profile, suite="stress", runs=4, pairs=["gcc-bfd"])
        bench.dump(path / "manifest.json", dict(status="complete", source=rev, scripts={}, presets={},
                   args=args, host={}, family="gcc", profile=profile, measured_pairs=["gcc-bfd"]))
        bench.dump(path / "versions.json", {"gcc": "fixture"})
        bench.dump(path / "summary.json", [dict(profile=profile, case="stress-driver", pair="gcc-bfd", n=4,
                   wall_p50_ms=wall, wall_p95_ms=wall, cpu_p50_ms=1, rss_max_kib=42, speedup_vs_bfd=1)])
        return dict(status="complete", pairs={"gcc-bfd": dict(status="complete")})

    def test_ratio_same_pair_and_missing_profile(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            states = {"gcc/base": self.fixture(root, "base", 10),
                      "gcc/asan": dict(status="blocked", pairs={"gcc-bfd": dict(status="blocked")}),
                      "gcc/tsan": self.fixture(root, "tsan", 30),
                      "gcc/lto-asan": self.fixture(root, "lto-asan", 50)}
            bench.aggregate(root, states, "fixture")
            rows = json.loads((root / "comparison.json").read_text())
            self.assertEqual([r["profile_over_base"] for r in rows], [1, 3, 5])
            self.assertIsNone(rows[2]["lto_over_native"])
            self.assertIn("| gcc/asan | blocked |", (root / "report.md").read_text())
            states["gcc/base"]["status"] = "failed"
            bench.aggregate(root, states, "fixture")
            self.assertIsNone(json.loads((root / "comparison.json").read_text())[0]["profile_over_base"])

    def test_changed_sources_block_comparison(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            states = {"gcc/base": self.fixture(root, "base", 10),
                      "gcc/asan": self.fixture(root, "asan", 20, "different")}
            with self.assertRaises(SystemExit):
                bench.aggregate(root, states, "fixture")

    def test_missing_case_blocks_comparison(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            states = {"gcc/base": self.fixture(root, "base", 10)}
            bench.dump(root / "gcc/base/summary.json", [])
            with self.assertRaises(SystemExit):
                bench.aggregate(root, states, "fixture")

    def test_partial_run_returns_nonzero_and_runs_later_groups(self):
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / "new"
            args = bench.parse(["--out", str(out), "--profile", "all", "--smoke", "--pairs", "gcc-bfd"])
            observed = []
            def execute(a, state):
                observed.append(a.profile)
                if a.profile == "asan":
                    raise pf.Blocked("missing runtime")
                if a.profile == "lto":
                    raise RuntimeError("link error")
                state.update(self.fixture(out, a.profile, 10))
            with patch.object(bench, "parse", return_value=args), patch.object(bench, "run_profile", execute), patch("sys.stderr"):
                with self.assertRaises(SystemExit):
                    bench.main()
            self.assertEqual(observed, list(pf.profiles_for("gcc")))
            result = json.loads((out / "matrix.json").read_text())
            self.assertEqual(result["status"], "incomplete")
            self.assertEqual(result["profiles"]["gcc/asan"]["status"], "blocked")
            self.assertEqual(result["profiles"]["gcc/lto"]["status"], "failed")
            self.assertEqual(result["profiles"]["gcc/lto-tsan"]["status"], "complete")

    def test_missing_linker_does_not_hide_others(self):
        with tempfile.TemporaryDirectory() as tmp:
            a = bench.parse(["--out", tmp, "--profile", "full-lto-asan"])
            state = {}
            with patch("benchmark.shutil.which", side_effect=lambda ld: None if ld == "ld.bfd" else ld), \
                    patch.object(bench, "driver_probe"), patch.object(pf, "preflight",
                    side_effect=[RuntimeError("link error"), None]), patch("sys.stderr"):
                selected = bench.preflight_pairs(a, state)
            self.assertEqual(selected, ["clang-wild"])
            self.assertEqual(state["clang-bfd"]["status"], "blocked")
            self.assertEqual(state["clang-mold"]["status"], "failed")
            self.assertEqual(state["clang-wild"]["status"], "ready")


if __name__ == "__main__":
    unittest.main()
