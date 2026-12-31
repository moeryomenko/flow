"""Synthetic data only. No user profile is created by these tests."""
from contextlib import redirect_stdout
import io
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch
from types import SimpleNamespace

import calibrate as c


CPUS = [1, 2, 3, 4, 5]
GRID = c.HERE / "grid.json"
BUDGETS, RULES = c.load_grid(GRID)
LIMITS = (.98, 1.05, 12)
WIN = "b5-p31"


def args(**extra):
    vals = dict(exe=Path(c.sys.executable), grid=GRID, cpus=CPUS, seed=10,
                samples=1024, screen_blocks=2, blocks=8, timeout=10,
                min_speed=.98, max_tail=1.05, max_switches=12, smoke=False,
                exhaustive=False, keep=2)
    return SimpleNamespace(**(vals | extra))


def series(policy=c.DEFAULT, count=512, mode="adaptive"):
    # ABBA followed by an alternating winner, known before each window.
    warm, csv = [], [",".join(c.COLUMNS)]
    for i in range(count + c.WARMUP):
        group, offset = divmod(i, 16 + policy["dwell"])
        prefer = "refill" if group % 2 == 0 else "fixed"
        chosen = ("fixed", "refill", "refill", "fixed")[i % 4] if offset < 16 else prefer
        if mode != "adaptive":
            chosen = mode
        wall = 800 if chosen == prefer else 1000
        if i < c.WARMUP:
            if mode == "adaptive":
                warm.append((chosen, wall, 100))
        else:
            j = i-c.WARMUP
            csv.append(f"{j},{wall},100,700,1,{1+j%2},{chosen},7,9,1100")
    return warm, csv


def diagnostic(warm, budget, rule, mode="adaptive"):
    witness = {"fixed": 1, "refill": 2, "adaptive": 3}[mode]
    return [f"P2 charge witnesses={witness}",
            "P2 budget=" + ",".join(map(str, [*budget["rate"], budget["scale"]])),
            "P2 policy=" + ",".join(str(rule[k]) for k in c.KEYS),
            *[f"P2 warmup={i},{m},{w},{t}" for i, (m, w, t) in enumerate(warm)]]


def metrics(arm, phase):
    changed = int("-p" in arm and phase in ("phased", "shifted"))
    return dict(pairs_s=108 if arm == WIN else 100, ts_p99_ns=100, ves_p99_ns=100,
                wall_p99_ns=100, samples=1024, decisions=12, changes=2*changed,
                entries=changed, exits=changed, guard_exits=0, guard_windows=0, retries=0,
                vote_phases=dict(entries=["sparse"] if changed else [], exits=["dense"] if changed else []),
                selection={"dense": {"refill": 256, "fixed": 768}})


def blocks(arms, phases, count=8):
    return [{p: {a: metrics(a, p) for a in arms} for p in phases} for _ in range(count)]


def fake_blocks(layout):
    result = []
    for group in layout:
        b = {}
        for phase, arm in group["order"]:
            b.setdefault(phase, {})[arm] = metrics(arm, phase)
        result.append(b)
    return result


class Calibration(unittest.TestCase):
    def test_budget_bounds(self):
        raw = json.loads(GRID.read_text())
        self.assertEqual(len(BUDGETS), 9)
        self.assertEqual(BUDGETS["b2"]["burst"], [2056, 1028, 256, 256])
        for bad in (False, 1.5, 0, c.U64 + 1):
            raw["candidates"][0]["rate"][1] = bad
            with self.assertRaises(ValueError):
                c.profiles(raw)
        for key, bad in (("scale", 17), ("scale", -1), ("scale", True),
                         ("rate", [8, 8, 8, 9]), ("rate", [8, 8])):
            raw = json.loads(GRID.read_text())
            raw["candidates"][0][key] = bad
            with self.assertRaises(ValueError):
                c.profiles(raw)
        raw["candidates"][0] = raw["reference"]
        with self.assertRaises(ValueError):
            c.profiles(raw)

    def test_policy_axes(self):
        self.assertEqual(len(RULES), 32)
        self.assertEqual(RULES["p0"], c.DEFAULT)
        self.assertEqual(list(RULES["p31"].values()), [4, 2, 5, 32, 2])
        for k, (low, high) in c.BOUNDS.items():
            for value in (low-1, high+1, 1.5, True, c.DEFAULT[k]):
                raw = json.loads(GRID.read_text())
                raw["axes"][k] = [c.DEFAULT[k], value]
                with self.assertRaises(ValueError):
                    c.policies(raw)
        for axis in ([], [4, 8], "8", None):
            raw["axes"]["entry_pct"] = axis
            with self.assertRaises(ValueError):
                c.policies(raw)
        with tempfile.TemporaryDirectory() as tmp:
            f = Path(tmp)/"bad.json"
            f.write_text('{"axes":{}, "axes":{}}')
            with self.assertRaisesRegex(ValueError, "duplicate grid key"):
                c.load_grid(f)

    def test_replay_and_cycle(self):
        for label in ("p0", "p31"):
            pol = RULES[label]
            warm, data = series(pol)
            stats, outputs = c.parse(iter(data), 512, CPUS, "adaptive", "phased", pol, 0, warm)
            self.assertEqual(outputs, [(7, 9)]*512)
            self.assertEqual(stats["changes"], 6 if label == "p0" else 10)
            self.assertEqual(stats["decisions"], 6 if label == "p0" else 11)
            self.assertAlmostEqual(stats["pairs_s"], 1e9/1100)
            self.assertEqual(stats["retries"], 512)
            self.assertEqual(stats["ts_cpu"], {"1": 256, "2": 256})
            self.assertEqual(set(stats["selection"]), {"dense", "sparse"})
        self.assertEqual(c.p99(list(range(1, 101))), 99)

    def test_warmup_and_evidence(self):
        pol = RULES["p31"]
        warm, csv = series(pol)
        diag = diagnostic(warm, BUDGETS["b5"], pol)
        observed = c.evidence(diag, "adaptive", BUDGETS["b5"], pol)
        self.assertEqual(warm, observed)
        for bad in (diag[1:], diag[:-1], diag + [diag[1]], diag + [diag[-1]], diag[:3] + diag[4:]):
            with self.assertRaises(ValueError):
                c.evidence(bad, "adaptive", BUDGETS["b5"], pol)
        for budget, rule in ((BUDGETS["b1"], pol), (BUDGETS["b5"], RULES["p0"])):
            with self.assertRaises(ValueError):
                c.evidence(diag, "adaptive", budget, rule)
        warm[1] = ("refill", 800, 103)
        with self.assertRaisesRegex(ValueError, "dwell"):
            c.parse(iter(csv), 512, CPUS, "adaptive", "phased", pol, 0, warm)

    def test_reject_corrupt_input(self):
        for i, index, value in [(0, 0, 17), (0, 1, 0), (0, 2, 1001), (0, 3, 1001),
                                (1, 4, 100001), (1, 5, 3), (0, 9, 799), (0, 8, -1),
                                (50, 6, "fixed"), (1, 6, "fixed")]:
            warm, data = series()
            fields = data[1+i].split(",")
            fields[index] = str(value)
            data[1+i] = ",".join(fields)
            with self.subTest(i=i, index=index), self.assertRaises(ValueError):
                c.parse(iter(data), 512, CPUS, "adaptive", "phased", c.DEFAULT, 0, warm)
        for count in (511, 513):
            warm, data = series(count=count)
            with self.assertRaises(ValueError):
                c.parse(iter(data), 512, CPUS, "adaptive", "phased", c.DEFAULT, 0, warm)
        with self.assertRaises(ValueError):
            c.parse(iter(series()[1]), 512, CPUS, "fixed", "dense", c.DEFAULT, 0, [])

    def test_shifted(self):
        self.assertNotIn("shifted", c.TRAIN)
        self.assertIn("shifted", c.HOLDOUT)
        points = [0, 36, 37, 185, 186, 268, 269, 511, 512]
        actual = [c.phase_at("shifted", t, 0) for t in points]
        self.assertEqual(actual, ["dense", "dense", "sparse", "sparse", "dense",
                                  "dense", "sparse", "sparse", "dense"])
        self.assertEqual(c.phase_at("shifted", 0, 37), "sparse")

    def test_independent_plans(self):
        params = (["b0-fixed", "b1-p0"], c.TRAIN, 123, 8)
        seen = set()
        for stage in c.STAGES:
            a = c.plan(*params, stage)
            self.assertEqual(a, c.plan(*params, stage))
            for i in range(0, 8, 2):
                if stage != "holdout":
                    self.assertEqual(a[i]["order"][::-1], a[i+1]["order"])
                self.assertEqual(len(set(a[i]["order"])), 6)
            seeds = {row["seed"] for row in a}
            self.assertFalse(seen & seeds)
            seen.update(seeds)

    def test_screen_retains_every_budget(self):
        all_arms = c.screen_arms(BUDGETS, RULES)
        self.assertEqual(len(set(all_arms)), 288)
        data = blocks(all_arms, c.TRAIN, 2)
        keep, _ = c.screen(data, BUDGETS, RULES, 2, 12, .98, 1.05)
        self.assertEqual(len(set(keep)), 26)
        self.assertIn(WIN, keep)
        self.assertNotIn("b0-p0", keep)
        for name in BUDGETS:
            self.assertEqual(sum(a.startswith(name+"-") and not a.endswith("-p0") for a in keep), 2)
        plan = c.preview(BUDGETS, RULES, args())
        self.assertEqual(plan["full_processes_max"], 3232)
        self.assertEqual(c.preview(BUDGETS, RULES, args(exhaustive=True))["full_processes_max"], 7384)

    def test_joint_objective_and_no_candidate(self):
        arms = ["b3-p0", WIN, "b5-p0", "b0-p31"]
        data = blocks(c.training_arms(arms), c.TRAIN)
        self.assertEqual(c.choose(data, arms, BUDGETS, *LIMITS)[0], WIN)
        for block in data:
            block["shifted"] = {}  # inaccessible data must not enter the ranking
            block["sparse"][WIN]["pairs_s"] = 97
        self.assertEqual(c.choose(data, arms, BUDGETS, *LIMITS)[0], "b5-p0")
        for block in data:
            for a in arms:
                block["dense"][a]["ves_p99_ns"] = 106
        self.assertIsNone(c.choose(data, arms, BUDGETS, *LIMITS)[0])

    def test_independent_controls_and_bounds(self):
        arms = c.confirmation_arms(WIN)
        self.assertEqual(set(arms), {WIN, "b0-p0", "b0-fixed", "b5-fixed", "b5-p0",
                                     "b0-p31", "b0-refill", "b5-refill"})
        for a in (WIN, "b0-p0", "b0-p1", "b1-p0"):
            self.assertEqual(len(c.confirmation_arms(a)), len(set(c.confirmation_arms(a))))
        data = blocks(arms, c.HOLDOUT)
        for sample in data:
            sample["phased"]["b5-refill"]["ts_p99_ns"] = 10
        result = c.validate(data, WIN, *LIMITS)
        self.assertEqual(len(result["comparisons"]), 7)
        self.assertFalse(result["failures"])
        for ctrl in c.controls(WIN):
            for metric in c.METRICS:
                single = blocks(arms, c.HOLDOUT)
                single[0]["shifted"][ctrl][metric] = 120 if metric == "pairs_s" else 90
                # One of eight blocks regresses. The median passes, the interval fails.
                failures = c.validate(single, WIN, *LIMITS)["failures"]
                self.assertEqual(len(failures), 1)
                self.assertIn(ctrl+"/shifted/"+metric, failures[0])
        self.assertTrue(c.validate(data[:5], WIN, *LIMITS)["failures"])

    def test_churn_and_guard_only_are_inconclusive(self):
        data = blocks(c.confirmation_arms(WIN), c.HOLDOUT)
        data[0]["dense"][WIN].update(changes=13, entries=7, exits=6)
        for block in data[:5]:
            block["shifted"][WIN].update(exits=0, guard_exits=1, vote_phases=dict(entries=["sparse"], exits=[]))
        failures = c.validate(data, WIN, *LIMITS)["failures"]
        self.assertTrue(any("changes_per_1000" in r for r in failures))
        self.assertTrue(any("insufficient two-way" in r for r in failures))

    def test_last_vote_without_confirmed_dwell(self):
        pol = RULES["p31"]
        warm, csv = series(pol, 2048)
        rows = warm + [(v[6], int(v[1]), int(v[2])) for v in (s.split(",") for s in csv[1:])]
        info = c.verify_selection(rows, pol, 32, "phased")
        self.assertEqual((info["decisions"], info["changes"]), (43, 42))
        held = rows + [("fixed", 800, 100)]
        self.assertEqual(c.verify_selection(held, pol, 32, "phased")["changes"], 43)

    def test_opposite_phases_required(self):
        trials = blocks(c.confirmation_arms(WIN), c.HOLDOUT)
        for block in trials:
            block["shifted"][WIN]["vote_phases"] = dict(entries=["dense"], exits=["dense"])
        self.assertTrue(c.validate(trials, WIN, *LIMITS)["failures"])

    def test_workload_identity(self):
        truth = {"dense": (7, 9), "sparse": (7, 10)}
        valid = {ph: [truth[c.phase_at(ph, i, 73)] for i in range(512)] for ph in c.HOLDOUT}
        c.check_inputs(valid, 73)
        with self.assertRaisesRegex(ValueError, "wrong workload"):
            c.check_inputs(valid, 74)
        valid["shifted"] = valid["phased"]
        with self.assertRaisesRegex(ValueError, "wrong workload"):
            c.check_inputs(valid, 73)

    def test_checksum_mismatch(self):
        layout = c.plan(["b1-p0", "b0-fixed"], ["dense"], 10, 1, "train")
        with tempfile.TemporaryDirectory() as d, redirect_stdout(io.StringIO()), \
                patch.object(c, "capture", side_effect=[({}, [(7, 8)]), ({}, [(7, 9)])]):
            with self.assertRaisesRegex(ValueError, "checksum differs"):
                c.run_blocks({}, Path(d) / "blocks", layout)

    def test_capture_cli_and_drift(self):
        exe = Path(__file__)
        d = dict(profiles=BUDGETS, policies=RULES, binary=str(exe),
                 cpus=CPUS, samples=512, timeout=1, host={}, sha256=c.sha(exe))

        def execute(command, cpus, timeout, folder, receipt):
            self.assertEqual(len(command), 20)
            self.assertEqual(command[8:10], ["shifted", "adaptive"])
            self.assertEqual(command[10:15], ["20000000", "12000000", "12000000", "1000000000", "4"])
            self.assertEqual(command[15:], ["4", "2", "5", "32", "2"])
            warm, data = series(RULES["p31"])
            (folder/"samples.csv").write_text("\n".join(data)+"\n")
            (folder/"stderr.log").write_text("\n".join(diagnostic(warm, BUDGETS["b5"], RULES["p31"])))

        with tempfile.TemporaryDirectory() as tmp, patch.object(c, "execute", execute):
            with patch.object(c, "machine", return_value={}):
                stats, _ = c.capture(d, Path(tmp)/"ok", WIN, "shifted", 1)
                self.assertEqual(stats["decisions"], 11)
            with patch.object(c, "machine", side_effect=[{}, {"boot": "changed"}]):
                with self.assertRaisesRegex(ValueError, "drift"):
                    c.capture(d, Path(tmp)/"drift", WIN, "shifted", 1)

    def test_campaign_publication(self):
        for case in ("pass", "full", "smoke", "fail", "no-candidate", "partial", "drift", "tamper"):
            calls = []
            def execute(d, folder, layout):
                calls.append(folder.name)
                results = fake_blocks(layout)
                if folder.name == "holdout":
                    if case == "partial":
                        raise ValueError("partial")
                    if case == "fail":
                        results[0]["shifted"][WIN]["ts_p99_ns"] = 106
                    if case == "tamper":
                        (folder.parent/"selection.json").write_text("{}")
                if folder.name == "train" and case == "no-candidate":
                    for block in results:
                        block["dense"]["b0-p0"]["pairs_s"] = 200
                return results

            with self.subTest(case=case), tempfile.TemporaryDirectory() as tmp, \
                    patch.object(c, "machine", side_effect=[{}, {"drift": 1} if case == "drift" else {}]), \
                    patch.object(c, "run_blocks", side_effect=execute):
                out = Path(tmp)
                config = args(smoke=case == "smoke", exhaustive=case == "full")
                if case in {"partial", "drift", "tamper"}:
                    with self.assertRaisesRegex(ValueError, "partial|drift"):
                        c.campaign(config, out)
                else:
                    status = c.campaign(config, out)
                    self.assertEqual(status, {"pass": "VALIDATED", "full": "VALIDATED",
                                     "smoke": "SMOKE_ONLY"}.get(case, "INCONCLUSIVE"))
                self.assertEqual((out / "validated").exists(), case in ("pass", "full"))
                self.assertEqual(calls.count("holdout"), int(case != "smoke"))
                self.assertEqual("screen" in calls, case not in ("full", "smoke"))
                if case in ("pass", "full"):
                    profile = json.loads((out/"validated/profile.json").read_text())
                    self.assertEqual(profile["budget"], BUDGETS["b5"])
                    self.assertEqual(profile["policy"], RULES["p31"])
                    self.assertIn("20000000ULL", (out/"validated/profile.hpp").read_text())
                    self.assertIn(".dwell = 32U", (out/"validated/profile.hpp").read_text())
                    self.assertIn("| b5-p31 | shifted |", (out/"report.md").read_text())
                if case == "fail":
                    self.assertEqual(json.loads((out/"selection.json").read_text())["selected"], WIN)


if __name__ == "__main__":
    unittest.main()
