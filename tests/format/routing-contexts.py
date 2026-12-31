"""Regression tests for the standalone routing database. Run at the Flow root."""
import argparse
from collections import Counter
import json
from pathlib import Path
import runpy
import shlex
import unittest

ROOT = Path.cwd()
BUILD = ROOT / "build"
ROUTING = BUILD / "format-routing"
UT = BUILD / "format-ut/include"
PRODUCT = BUILD / "format-product-install/include"
CONTRACTS = ROOT / "tests/execution-v2/contracts"
# Use the installed consumer's independent test oracle, not the database under test.
INVENTORY = runpy.run_path(".github/ci/execution-routing.py")["sources"](ROUTING)
TARGETS = {path: target for target, path in INVENTORY}
SOURCES = set(TARGETS)


def source(row):
    return (Path(row["directory"]) / row["file"]).resolve()


def validate(databases):
    rows = databases.get(ROUTING, [])
    found = Counter(map(source, rows))
    expected = Counter(SOURCES)
    if not expected or found != expected:
        raise ValueError(f"routing entries: missing {expected - found}, extra {found - expected}")
    for directory, entries in databases.items():
        if directory != ROUTING:
            for row in entries:
                if source(row) in SOURCES:
                    raise ValueError(f"{row['file']}: also present in {directory}")

    for row in rows:
        path = source(row)
        args = row["arguments"] if "arguments" in row else shlex.split(row["command"])
        output = ROUTING / row["output"]
        target = ROUTING / "CMakeFiles" / (TARGETS[path] + ".dir")
        if (Path(row["directory"]) != ROUTING or Path(args[0]).name != "clang++"
                or not output.is_relative_to(target) or output.name != path.name + ".o"
                or ROUTING / args[args.index("-o") + 1] != output
                or args.count(str(path)) != 1):
            raise ValueError(f"{path}: wrong routing command or object")
        # Ninja emits separate -isystem operands for both imported include roots.
        includes = [Path(args[i + 1]) for i, arg in enumerate(args) if arg == "-isystem"]
        extra = any(a.startswith(("-I", "-iquote", "-idirafter"))
                    or (a.startswith("-isystem") and a != "-isystem") for a in args)
        if includes != [UT, PRODUCT] or extra:
            raise ValueError(f"{path}: unexpected include search path {includes}")
        if [a for a in args if a.startswith("-std=")] != ["-std=c++23"]:
            raise ValueError(f"{path}: expected portable C++23")
        # Both profile macros use defined(...), so even a definition of 0 matters.
        if any(a.removeprefix("-D").split("=")[0] in {
                "FLOW_EXECUTION_CXX26_PACKS", "FLOW_EXECUTION_STRICT_CXX26",
                "FLOW_EXECUTION_PROFILE_PROBE"} for a in args):
            raise ValueError(f"{path}: incompatible execution definition")
        if not {"-Wall", "-Wextra", "-Wpedantic", "-Werror", "-c"} <= set(args):
            raise ValueError(f"{path}: missing target flags")


def fixture():
    rows = []
    for path in sorted(SOURCES):
        obj = Path("CMakeFiles") / (TARGETS[path] + ".dir") / "contracts" / (path.name + ".o")
        args = ["clang++", "-isystem", str(UT), "-isystem", str(PRODUCT),
                "-std=c++23", "-Wall", "-Wextra", "-Wpedantic", "-Werror",
                "-o", str(obj), "-c", str(path)]
        rows.append(dict(file=str(path), directory=str(ROUTING),
                         command=shlex.join(args), output=str(ROUTING / obj)))
    return rows


class RoutingContexts(unittest.TestCase):
    def test_complete(self):
        validate({ROUTING: fixture()[::-1]})

    def test_missing_duplicate_or_competing(self):
        rows = fixture()
        with self.assertRaises(ValueError):
            validate({})
        for i, row in enumerate(rows):
            with self.subTest(file=row["file"]):
                with self.assertRaises(ValueError):
                    validate({ROUTING: rows[:i] + rows[i + 1:]})
                with self.assertRaises(ValueError):
                    validate({ROUTING: rows + [row]})
                with self.assertRaises(ValueError):
                    validate({ROUTING: rows, BUILD / "format-main-context": [row]})

    def test_wrong_context(self):
        first, *rest = fixture()
        for old, new in ((str(UT), str(ROOT / "include")),
                         (str(PRODUCT), str(BUILD / "format-diagnostic-install/include")),
                         ("-std=c++23", "-std=c++26"),
                         ("-Wall", "-Wall -DFLOW_EXECUTION_CXX26_PACKS=0"),
                         ("-Wall", "-Wall -D FLOW_EXECUTION_STRICT_CXX26=1"),
                         ("-Wall", "-Wall -DFLOW_EXECUTION_PROFILE_PROBE"),
                         ("-Werror", ""), ("-isystem", "-I"),
                         ("-Wall", "-Wall -isystem/other")):
            with self.subTest(change=(old, new)), self.assertRaises(ValueError):
                bad = dict(first, command=first["command"].replace(old, new))
                validate({ROUTING: [bad, *rest]})
        with self.assertRaises(ValueError):
            validate({ROUTING: [dict(first, output=rest[0]["output"]), *rest]})


class PreparedContexts(unittest.TestCase):
    def test_databases_passed_to_native_check(self):
        validate({ROOT / d: json.loads((d / "compile_commands.json").read_text())
                  for d in options.build_dir})

    def test_snapshot_inputs(self):
        for path in [*SOURCES, UT / "boost/ut.hpp", PRODUCT / "flow/execution.hpp",
                     PRODUCT / "flow/version.hpp"]:
            self.assertEqual(path.resolve(strict=True), path)
            self.assertGreater(path.stat().st_size, 0)
        self.assertEqual((PRODUCT / "flow/version.hpp").read_bytes(),
                         (BUILD / "format-product/include/flow/version.hpp").read_bytes())


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--prepared", action="store_true")
    parser.add_argument("--build-dir", action="append", type=Path, default=[])
    options = parser.parse_args()
    if options.prepared != bool(options.build_dir):
        parser.error("use --prepared together with the --build-dir list from check")
    suite = unittest.defaultTestLoader.loadTestsFromTestCase(RoutingContexts)
    if options.prepared:
        suite.addTests(unittest.defaultTestLoader.loadTestsFromTestCase(PreparedContexts))
    raise SystemExit(not unittest.TextTestRunner(verbosity=2).run(suite).wasSuccessful())
