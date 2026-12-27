"""Offline contract checks. Run with unittest discover from the Flow root."""
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

import benchmark as bench
import verify


class Presets(unittest.TestCase):
    def test_driver_options(self):
        for pair in verify.PAIRS:
            family, linker = pair.split("-")
            cc, ld, flag, tool = verify.settings(pair)
            self.assertEqual(cc, {"gcc": "g++", "clang": "clang++"}[family])
            self.assertEqual(ld, linker)
            self.assertEqual(tool, {"bfd": "ld.bfd", "mold": "ld.mold", "wild": "wild"}[ld])
            self.assertEqual(flag, "--ld-path=wild" if pair == "clang-wild" else "-fuse-ld="+ld)
            self.assertEqual(verify.preset_args(pair),
                             ["--preset", family, "-DCMAKE_LINKER_TYPE:STRING=BFD"]
                             if ld == "bfd" else ["--preset", pair])

    def test_checked_in_workflows(self):
        data = json.loads(Path("CMakePresets.json").read_text())
        self.assertEqual(data["version"], 12)
        items = {}
        for k in ("configure", "build", "test", "package", "workflow"):
            records = data[k+"Presets"]
            items[k] = {rec["name"]: rec for rec in records}
            self.assertEqual(len(items[k]), len(records))
        for name in ("gcc", "clang", "format", "ninja-release"):
            self.assertNotIn("CMAKE_LINKER_TYPE", items["configure"][name].get("cacheVariables", {}))
        self.assertEqual(items["configure"]["ninja-release"]["binaryDir"],
                         "$"+"{sourceDir}/build/$"+"{presetName}")
        self.assertEqual(items["test"]["strict-tests"]["execution"]["noTestsAction"], "error")
        for pair in verify.PAIRS:
            cc, ld = pair.split("-")
            if ld == "bfd":
                continue
            mixin = "flow-linux-" + ld
            self.assertEqual(items["configure"][pair]["inherits"], [mixin, cc])
            hidden = items["configure"][mixin]
            self.assertTrue(hidden["hidden"])
            self.assertEqual(hidden["condition"]["rhs"], "Linux")
            self.assertEqual(hidden["cacheVariables"]["CMAKE_LINKER_TYPE"]["value"], ld.upper())
            for kind in ("build", "test", "package"):
                self.assertEqual(items[kind][pair]["configurePreset"], pair)
                self.assertEqual(items[kind][pair]["inherits"], cc)
            self.assertEqual(items["test"][cc]["inherits"], "strict-tests")
            self.assertEqual(items["workflow"][pair]["steps"],
                             [{"name": pair, "type": t} for t in ("configure","build","test","package")])


class Evidence(unittest.TestCase):
    @patch("builtins.print")
    def test_elf_identity_and_nodelete(self, _print):
        for ld, actual in [("mold", "mold 3.1.0"), ("wild", "Linker: Wild version 0.1.0"),
                           ("wild", "Wild 0.11.0 (compatible with GNU linkers)")]:
            with patch.object(verify, "run", return_value=actual):
                verify.marker("test", ld)
                with self.assertRaises(SystemExit):
                    verify.marker("test", "bfd")
        with patch.object(verify, "run", return_value="GCC 16.2.1"):
            with self.assertRaises(SystemExit):
                verify.marker("test", "mold")
        with patch.object(verify, "run", return_value="(FLAGS_1) Flags: NOW"):
            with self.assertRaises(SystemExit):
                verify.nodelete("test", True)
        with patch.object(verify, "run", return_value="(FLAGS_1) Flags: NOW NODELETE"):
            verify.nodelete("test", True)
            with self.assertRaises(SystemExit):
                verify.nodelete("test", False)

    def test_clean_relink_plan(self):
        line = "[1/1] : && /usr/bin/clang++ --ld-path=wild x.o -o " + bench.TARGET + " && :"
        self.assertEqual(bench.check_relink("ninja: Entering directory /tmp\n"+line, "--ld-path=wild"), line)
        for bad in (line + "\n" + line, line.replace("[1/1]", "[1/2]"),
                    line.replace("x.o", "-c main.cpp"), line.replace("wild", "mold"),
                    line.replace("x.o", "-fuse-ld=bfd x.o"), line.replace(bench.TARGET, "other"),
                    "ninja: no work to do."):
            with self.assertRaises(SystemExit):
                bench.check_relink(bad, "--ld-path=wild")

    def test_cache(self):
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / "CMakeCache.txt"
            path.write_text("CMAKE_LINKER_TYPE:STRING=WILD\n")
            verify.check_cache(path, "wild")
            with self.assertRaises(SystemExit):
                verify.check_cache(path, "mold")

    def test_host_gate(self):
        cpu = dict(cpu="AMD Ryzen 7 7800X3D 8-Core Processor", machine="x86_64", hypervisor=False)
        bench.check_host(cpu, False)
        for other in (dict(cpu, cpu="AMD EPYC"), dict(cpu, hypervisor=True)):
            with self.assertRaises(SystemExit):
                bench.check_host(other, False)
            bench.check_host(other, True)
        with self.assertRaises(SystemExit):
            bench.parse(["--pairs", "gcc-bfd", "--out", "a"])

    @patch("builtins.print")
    def test_loader_error_is_not_a_negative_control(self, _print):
        with patch.object(verify.sp, "run") as process:
            process.return_value = verify.sp.CompletedProcess([], 2, "pinned.so: undefined symbol: __asan_init")
            with self.assertRaisesRegex(RuntimeError, "undefined symbol"):
                verify.run("lifetime", "ordinary.so", expected=2)
            process.return_value = verify.sp.CompletedProcess([], 2, "")
            verify.run("lifetime", "ordinary.so", expected=2)

    def test_relink_hash_change(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            obj = root / "example.o"
            obj.write_bytes(b"first")
            run = bench.Bench(bench.parse(["--out", tmp]), "fixture")
            run.trees["gcc-bfd"] = root
            run.inputs = {"gcc-bfd": [(obj.name, bench.sha(obj))]}
            run.check_inputs("gcc-bfd")
            obj.write_bytes(b"second")
            with self.assertRaises(SystemExit):
                run.check_inputs("gcc-bfd")

    def test_compiler_and_runtime_diagnostics(self):
        for text, expected in (("x.cpp:2:1: error: x", "compile"),
                               ("ld.bfd: undefined reference to __real_abc", "symbol-wrap"),
                               ("undefined reference to x", "link"),
                               ("***Timeout 12", "ctest-timeout"),
                               ("***Timeout 12\\nWARNING: ThreadSanitizer: data race", "sanitizer")):
            self.assertEqual(verify.failure_kind(text), expected)

    def test_timer_and_failure(self):
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / "log"
            v = bench.timed([sys.executable, "-c", "print(32*7)"], path)
            self.assertGreater(v["wall_ms"], 0)
            self.assertGreater(v["rss_kib"], 0)
            self.assertEqual(path.read_text().splitlines()[-1], "224")
            with self.assertRaises(SystemExit):
                bench.timed([sys.executable, "-c", "raise SystemExit(3)"], path)

    def test_skipped_test_is_not_a_pass(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            tests = ["flow.installed-consumer", "flow.static-installed-consumer",
                     "flow.execution.installed-consumer", "flow.execution.registry-lifetime",
                     "flow.execution.registry-selection", "flow.execution.profile-dso-compatible",
                     "flow.execution.profile-dso-live-compatible", "flow.execution.profile-dso-reload-compatible",
                     "flow.execution.parallel-backend.faults", "flow.owner-free-lifetime"]
            tests.extend(["flow.erased", "flow.cleanup"])
            tests.extend(Path("tests/package-required.txt").read_text().splitlines())
            catalog = json.dumps({"tests": [{"name": name} for name in tests]})
            report = "<testsuite>" + "".join(f'<testcase name="{x}" status="run"/>' for x in tests) + "</testsuite>"
            with patch.object(verify, "run", return_value=catalog):
                (root/"results.xml").write_text(report)
                verify.verify_ctest(root)
                (root/"results.xml").write_text(report.replace('status="run"', 'status="disabled"', 1))
                with self.assertRaises(SystemExit):
                    verify.verify_ctest(root)


if __name__ == "__main__":
    unittest.main()
