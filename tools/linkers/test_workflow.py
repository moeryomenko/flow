"""Check the real Actions matrix, shell guard and verdict with offline fixtures."""
import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

import profiles as pf

try:
    import yaml
except ImportError:
    yaml = None  # The CI image requires python-yaml. It is optional locally.


ROOT = Path(__file__).resolve().parents[2]
CI = ROOT / ".github/ci/linkers.sh"
WORKFLOW = ROOT / ".github/workflows/flow-linkers.yml"


@unittest.skipUnless(yaml, "install PyYAML to validate the Actions matrix and summary")
class Compatibility(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        doc = yaml.load(WORKFLOW.read_text(), Loader=yaml.BaseLoader)
        cls.job = doc["jobs"]["compatibility"]
        matrix = cls.job["strategy"]["matrix"]
        cls.rows = [(item["compiler"], linker, item["profile"])
                    for item in matrix["toolchain"] for linker in matrix["linker"]]
        cls.summary = cls.job["steps"][-1]["run"]

    def test_exact_matrix(self):
        expected = [(cc, ld, profile) for cc in ("gcc", "clang")
                    for ld in ("bfd", "mold", "wild") for profile in pf.profiles_for(cc)]
        self.assertEqual(len(set(self.rows)), 60)
        self.assertCountEqual(self.rows, expected)
        self.assertEqual(set(self.job["strategy"]["matrix"]), {"toolchain", "linker"})
        self.assertEqual(self.job["strategy"]["fail-fast"], "false")
        self.assertNotIn("continue-on-error", self.job)
        self.assertEqual(self.job["env"]["PAIR"], "${{ matrix.toolchain.compiler }}-${{ matrix.linker }}")
        self.assertEqual(self.job["env"]["PROFILE"], "${{ matrix.toolchain.profile }}")

    def test_failed_probe_still_attempts_core_and_full(self):
        script = CI.read_text()
        loop = script[script.index("failed=()"):]
        with tempfile.TemporaryDirectory() as work:
            Path(work, "build").mkdir()
            stub = """pair=gcc-bfd profile=lto-asan jobs=1
as_runner=()
python3() { echo "$4" >> calls; [[ $4 != probe ]]; }
"""
            result = subprocess.run(["bash", "-eu", "-c", stub + loop], cwd=work,
                                    capture_output=True, timeout=5)
            self.assertEqual(result.returncode, 1)
            self.assertEqual(Path(work, "calls").read_text().splitlines(), ["probe", "core", "full"])
            self.assertEqual(Path(work, "build/linker-stage.txt").read_text().strip(), "modes-failed")

    def test_container_argument_guard(self):
        # Exercise only validation. Do not execute any provisioning commands.
        script = CI.read_text()
        guard = script[script.index("if [[ $#"):script.index("export CMAKE_GENERATOR")]
        for cc, ld, profile in self.rows + [
                ("clang", "wild", "lto"), ("gcc", "bfd", "full-lto-asan"),
                ("gcc", "mold", "thin-lto"), ("clang", "bfd", "full-lto-asan-tsan"),
                ("gcc", "lld", "lto-ubsan"), ("gcc", "bfd", "asan-tsan")]:
            with self.subTest(cc=cc, ld=ld, profile=profile):
                result = subprocess.run(["bash", "-eu", "-c", guard, "guard", f"{cc}-{ld}", profile],
                                        capture_output=True, timeout=5)
                self.assertEqual(result.returncode, 0 if (cc, ld, profile) in self.rows else 2)

    def verdict(self, profile="full-lto-asan", compiler="clang", *, stage="complete",
                check="success", upload="success", status=None, probe=None, fault=None):
        pair = compiler + "-wild"
        flags = pf.flags(profile, compiler)
        with tempfile.TemporaryDirectory() as work:
            output = Path(work) / "summary.md"
            root = Path(work) / "build"
            root.mkdir()
            (root / "linker-stage.txt").write_text(stage)
            for mode in ("probe", "core", "full"):
                row = dict(pair=pair, profile=profile, mode=mode, flags=flags,
                           lto=pf.lto_mode(profile), sanitizer=pf.sanitizer(profile),
                           status="passed", phase="complete")
                proof = dict(pair=pair, profile=profile, flags=flags, status="passed",
                             sanitizer=pf.sanitizer(profile), lto_mode=pf.lto_mode(profile),
                             objects={"main.o": "test", "entry.o": "test"},
                             instrumentation_calls=["call"], runtime_symbols=["symbol"])
                if mode == "core":
                    row.update(status or {})
                    proof.update(probe or {})
                    if fault == "missing":
                        continue
                folder = root / "linker-check" / f"{pair}-{profile}-{mode}-fixture"
                (folder / "profiles").mkdir(parents=True)
                (folder / "status.json").write_text(json.dumps(row))
                (folder / "versions.json").write_text(json.dumps({"ld": "test"}))
                if mode == "full" and fault != "no-consumers":
                    (folder / "full.json").write_text(json.dumps({k: {"status": "passed"}
                        for k in ("ctest", "core", "execution", "static", "package")}))
                if mode == "core" and fault == "no-probe":
                    continue
                (folder / "profiles/probe.json").write_text(json.dumps(proof))
                if mode != "probe":
                    built = dict(lto=pf.lto_mode(profile), sanitizer=pf.sanitizer(profile),
                                 profile=profile, checked_objects=["test.o"])
                    if mode == "core" and fault == "wrong-build":
                        built["lto"] = "thin-lto"
                    (folder / "compile-proof.json").write_text(json.dumps(built))
                    (folder / "link-command.txt").write_text("" if fault == "no-link" else "test")
                if mode == "full" and fault != "no-ctest":
                    (folder / "results.xml").write_text("<testsuite/>")
                if mode == "core" and fault == "duplicate":
                    other = folder.with_name(folder.name + "2")
                    other.mkdir()
                    (other / "status.json").write_text(json.dumps(row))
            env = dict(os.environ, PAIR=pair, PROFILE=profile, GITHUB_STEP_SUMMARY=str(output),
                       CHECK_OUTCOME=check, UPLOAD_OUTCOME=upload)
            result = subprocess.run(["bash", "-eu", "-c", self.summary], cwd=work, env=env,
                                    capture_output=True, text=True, timeout=10)
            summary = output.read_text()
            self.assertIn(f"### {pair} / {profile}", summary)
            self.assertEqual(result.returncode == 0, "— passed" in summary, result.stderr)
            return summary

    def test_canonical_profiles_with_complete_proofs(self):
        for compiler, ld, profile in self.rows:
            if ld == "wild":
                with self.subTest(compiler=compiler, profile=profile):
                    self.assertIn("— passed", self.verdict(profile, compiler))

    def test_incomplete_or_contradictory_evidence_fails(self):
        for case in (dict(stage="full"), dict(check="failure"), dict(upload="failure"),
                     dict(fault="missing"), dict(fault="duplicate"), dict(fault="no-probe"),
                     dict(fault="wrong-build"), dict(fault="no-link"), dict(fault="no-ctest"), dict(fault="no-consumers"),
                     dict(status={"phase": "build"}), dict(status={"status": "running"}),
                     dict(status={"lto": "thin-lto"}),
                     dict(status={"status": "failed"}), dict(status={"profile": "thin-lto-asan"}),
                     dict(probe={"flags": []}), dict(probe={"lto_mode": "thin-lto"}),
                     dict(probe={"sanitizer": "tsan"}), dict(probe={"status": "incomplete"}),
                     dict(probe={"objects": {}}), dict(probe={"instrumentation_calls": []}),
                     dict(probe={"runtime_symbols": []})):
            with self.subTest(case=case):
                self.assertIn("— failed", self.verdict(**case))
        self.assertIn("— blocked", self.verdict(status={"status": "blocked", "phase": "setup"}))


if __name__ == "__main__":
    unittest.main()
