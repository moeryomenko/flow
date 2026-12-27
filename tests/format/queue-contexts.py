"""Regression tests for the strict queue formatting contexts. Run at repo root."""
import argparse
import json
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile
import unittest

ROOT = Path.cwd()
BUILD = ROOT / "build/format"
UT = ROOT / "build/format-ut/include"
BENCH = Path("benchmarks/queue-protocol")
TEST = Path("tests/queue-protocol")
CONSUMER = Path("tests/consumer")
HEADER = Path("flow/ext/queue.hpp")
VARIANTS = ("parent", "wrap", "arm", "commit", "count-parent", "count-commit")
TARGETS = {
    BENCH / "bench.cpp": "flow-queue-bench-commit",
    BENCH / "count.cpp": "flow-queue-bench-count-commit",
    TEST / "queue-ut.cpp": "flow-queue-deterministic",
    TEST / "static-threaded.cpp": "flow-static-queue",
    CONSUMER / "static-queue.cpp": "flow-static-queue",
    CONSUMER / "static-queue-noalloc.cpp": "flow-static-queue-noalloc",
}


def select(db):
    return subprocess.run(
        ["jq", "-e", "--arg", "root", str(ROOT) + "/", "-f",
         "tools/native-format/ci-ut/main-context.jq"],
        text=True, input=json.dumps(db), capture_output=True, timeout=30)


def fixture():
    rows = []
    for path, target in TARGETS.items():
        project = BENCH if path.parent == BENCH else TEST
        obj = ("__/consumer/" if path.parent == CONSUMER else "") + path.name + ".o"
        output = project / "CMakeFiles" / (target + ".dir") / obj
        rows.append(dict(file=str(ROOT / path), output=str(output),
                         command=f"clang++ -o {output} -c {path}", directory=str(BUILD)))
    return rows


class QueueContexts(unittest.TestCase):
    def test_exact_selection(self):
        wanted = fixture()
        others = [dict(row, output=row["output"].replace(".dir/", "-other.dir/"))
                  for row in wanted]
        keep = [dict(file=str(ROOT / "tests/consumer/erased-allocation.cpp"),
                     output=name) for name in ("first", "second")]
        rows = others + wanted + keep + [dict(file=str(BUILD / "generated.cpp")),
                                         dict(file="/vendor/file.cpp")]
        for db in (rows, rows[::-1]):
            result = select(db)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertCountEqual(json.loads(result.stdout), wanted + keep)

    def test_missing_or_duplicate(self):
        rows = fixture()
        for row in rows:
            for changed in ([r for r in rows if r != row] +
                            [dict(row, output="other/" + row["output"])], rows + [row]):
                with self.subTest(file=row["file"], count=len(changed)):
                    result = select(changed)
                    self.assertNotEqual(result.returncode, 0)
                    self.assertIn("expected one", result.stderr)
                    self.assertIn(Path(row["file"]).name, result.stderr)

    def preprocess(self, source, *flags, error=None):
        # Use fixed argv only. Never run shell commands from a compilation DB.
        run = subprocess.run([args.cxx, "-std=c++23", "-E", *flags, "-Iinclude",
                              "-isystem", str(args.ut_include), str(source)],
                             stdout=subprocess.DEVNULL, stderr=subprocess.PIPE,
                             text=True, timeout=45)
        if error is None:
            self.assertEqual(run.returncode, 0, run.stderr)
        else:
            self.assertNotEqual(run.returncode, 0)
            self.assertIn(error, run.stderr)

    def test_guards(self):
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp)
            src = Path("include") / HEADER
            subprocess.run([sys.executable, BENCH / "variants.py", src, out], check=True)
            probe = out / "probe"
            subprocess.run([sys.executable, TEST / "instrument.py", src, probe / HEADER],
                           check=True)
            for number, name in enumerate(VARIANTS, 1):
                file = BENCH / ("count.cpp" if name.startswith("count-") else "bench.cpp")
                with self.subTest(variant=name):
                    include = "-I" + str(out / name)
                    expected = f"-DFLOW_QUEUE_EXPECTED_ID={number}"
                    message = "Unexpected queue variant in benchmark"
                    self.preprocess(file, include, expected)
                    self.preprocess(file, include, "-DFLOW_QUEUE_EXPECTED_ID=99", error=message)
                    self.preprocess(file, expected, error=message)
                    if number in (4, 6):
                        self.preprocess(file, include, error=message)
                        self.preprocess(file, "-Iinclude", include, expected, error=message)
            unit = TEST / "queue-ut.cpp"
            flag = "-DFLOW_QUEUE_PROBES=1"
            include = "-I" + str(probe)
            message = "Wrong bounded_queue header for this test target"
            self.preprocess(unit)
            self.preprocess(unit, flag, include)
            self.preprocess(unit, flag, error=message)
            self.preprocess(unit, include, error=message)
            self.preprocess(TEST / "static-threaded.cpp", "-DFLOW_QUEUE_REQUIRE_TSAN=1",
                            error="ThreadSanitizer instrumentation")

    def test_prepared_database(self):
        raw = json.loads((BUILD / "compile_commands.json").read_text())
        selected = json.loads(args.database.read_text())
        self.assertTrue((UT / "boost/ut.hpp").is_file())
        for path, target in TARGETS.items():
            with self.subTest(source=path):
                rows = [r for r in selected if r["file"] == str(ROOT / path)]
                self.assertEqual(len(rows), 1)
                row = rows[0]
                self.assertIn(row, raw)
                self.assertEqual(Path(row["directory"]), BUILD)
                flags = shlex.split(row["command"])
                obj = flags[flags.index("-o") + 1]
                self.assertIn("/CMakeFiles/" + target + ".dir/", obj)
                self.assertEqual(BUILD / obj, BUILD / row["output"])
                self.assertIn("-std=c++23", flags)
                self.assertFalse(any("FLOW_QUEUE_OVERLAY_ID" in f or
                                     "FLOW_QUEUE_PROBE_HEADER" in f for f in flags))
                if target.startswith("flow-static-"):
                    self.assertIn("-fno-exceptions", flags)
                    self.assertIn("-DTEST_WITHOUT_EXCEPTIONS", flags)
                    self.assertFalse(any("FLOW_QUEUE_REQUIRE_TSAN" in f for f in flags))
                    continue
                overlay = BUILD / path.parent / "generated"
                if path.parent == BENCH:
                    name = target.removeprefix("flow-queue-bench-")
                    overlay /= name
                    number = VARIANTS.index(name) + 1
                    self.assertIn(f"-DFLOW_QUEUE_EXPECTED_ID={number}", flags)
                    marker = f"#define FLOW_QUEUE_OVERLAY_ID {number}"
                else:
                    self.assertIn("-DFLOW_QUEUE_PROBES=1", flags)
                    self.assertIn(("-isystem", str(UT)), list(zip(flags, flags[1:])))
                    marker = "#define FLOW_QUEUE_PROBE_HEADER 1"
                self.assertLess(flags.index("-I" + str(overlay)),
                                flags.index("-I" + str(ROOT / "include")))
                self.assertEqual((overlay / HEADER).read_text().splitlines()[0], marker)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="clang++")
    parser.add_argument("--ut-include", type=Path, default=UT)
    parser.add_argument("--database", type=Path)
    args = parser.parse_args()
    suite = unittest.TestSuite(QueueContexts(name) for name in (
        "test_exact_selection", "test_missing_or_duplicate", "test_guards"))
    if args.database:
        suite.addTest(QueueContexts("test_prepared_database"))
    sys.exit(not unittest.TextTestRunner(verbosity=2).run(suite).wasSuccessful())
