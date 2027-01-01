"""Small synthetic positive and corruption controls, independent of a build."""

import json
from pathlib import Path
import runpy
import unittest
from xml.etree import ElementTree as ET

audit = runpy.run_path(str(Path(__file__).with_name("execution-routing.py")))
root = Path("/fixture")
consumer = root / "consumer"


class Controls(unittest.TestCase):
    def setUp(self):
        self.tests = []
        self.cases = []
        self.q = dict(
            stage="dispatch",
            reason="ready",
            allowed=8,
            cores=1,
            verified=1,
            workers=1,
            isa="avx2",
            policy="auto",
        )
        for program in audit["PROGRAMS"]:
            self.add(program)
        for program in audit["HARDWARE"]:
            self.add(program, True)
        self.rows = []
        for target, source in audit["sources"](consumer):
            obj = f"CMakeFiles/{target}.dir/{source.name}.o"
            args = [
                "/c++",
                "-isystem",
                "/ut",
                "-isystem",
                "/fixture/relocated/include",
                "-Werror",
                "-std=c++23",
                "-o",
                obj,
                "-c",
                str(source),
            ]
            row = dict(file=str(source), arguments=args, directory=str(consumer))
            self.rows.append(row)
        self.rows[-1]["command"] = " ".join(self.rows[-1].pop("arguments"))

    def add(self, program, hardware=False):
        name = audit["PREFIX"] + program + (".hardware" if hardware else "")
        test = dict(name=name, command=[str(consumer / program)], properties=[])
        case = ET.Element("testcase", name=name, status="run")
        output = ET.SubElement(case, "system-out")
        output.text = "all tests passed (1 asserts in 1 tests)"
        if hardware:
            test["command"].extend(["--hardware", "auto"])
            test["properties"].append(dict(name="SKIP_RETURN_CODE", value=77))
            output.text = "\n".join(
                ["VES " + json.dumps(self.q), *audit["HARDWARE"][program], output.text]
            )
        self.tests.append(test)
        self.cases.append(case)

    def reports(self):
        audit["validate"](self.tests, self.cases, consumer, "auto")

    def compile(self):
        audit["commands"](self.rows, root, Path("/ut"), Path("/c++"), "23", "none")

    def test_link_depfiles(self):
        obj = "CMakeFiles/retarget.dir/flow/tests/retarget.cpp.o"
        header = "    /fixture/relocated/include/flow/execution.hpp\n"
        record = ": #deps 1, deps mtime 123 (VALID)\n"
        parse = audit["dependency_records"]
        for extra in ("", "retarget" + record + header):
            self.assertEqual(
                parse(obj + record + header + extra, root, root / "relocated"),
                ({obj}, {obj}, set()),
            )
        # Link dependencies cannot satisfy an object's header proof.
        self.assertEqual(
            parse(
                obj + record + "    /lib/a\nretarget" + record + header,
                root,
                root / "relocated",
            ),
            ({obj}, set(), set()),
        )
        for bad in (
            "foreign" + record + header,
            "retarget" + record.replace("VALID", "STALE") + header,
            "x/y.o" + record + header,
            obj + record + header + obj + record + header,
            "retarget" + record + header + "retarget" + record + header,
            obj.replace("retarget.dir", "other.dir") + record + header,
            obj.replace("/flow", "/../flow") + record + header,
            obj + record + header.replace("relocated", "producer"),
            obj + record,
            header,
        ):
            with self.assertRaises(ValueError):
                parse(bad, root, root / "relocated")

    def test_complete(self):
        self.assertEqual(len(audit["BASE"]), 20)
        self.reports()
        self.compile()

    def test_missing_allocation(self):
        self.rows = [
            r
            for r in self.rows
            if not r["file"].endswith("erased-failure-allocation.cpp")
        ]
        self.assertRaisesRegex(ValueError, "erased-failure-allocation", self.compile)

    def test_include(self):
        self.rows[0]["arguments"][2] = "/other"
        self.assertRaisesRegex(ValueError, "include", self.compile)

    def test_substitution(self):
        self.rows[0]["file"] = "/elsewhere/transfer-routing.cpp"
        self.assertRaisesRegex(ValueError, "source", self.compile)

    def test_profile(self):
        self.assertRaisesRegex(
            ValueError,
            "profile",
            audit["manifest"],
            dict(
                schema_version=1,
                profile_revision="1.1",
                execution=dict(language_profile="strict"),
            ),
        )

    def test_no_execution(self):
        self.cases[0].find("system-out").text = ""
        self.assertRaisesRegex(ValueError, "missing Boost.UT", self.reports)

    def test_inventory(self):
        for cases in ([], self.cases[:-1], self.cases + self.cases[:1]):
            self.assertRaisesRegex(
                ValueError,
                "JUnit",
                audit["validate"],
                self.tests,
                cases,
                consumer,
                "auto",
            )
        self.tests[-1]["name"] = "unexpected"
        self.assertRaisesRegex(ValueError, "CTest", self.reports)

    def test_overrides(self):
        for prop in ("WILL_FAIL", "DISABLED", "SKIP_RETURN_CODE"):
            self.tests[0]["properties"] = [dict(name=prop, value=True)]
            self.assertRaises(ValueError, self.reports)
        self.tests[0]["properties"] = []
        self.tests[0]["command"].append("--hardware")
        self.assertRaisesRegex(ValueError, "command", self.reports)

    def test_failure_after_qualification(self):
        ET.SubElement(self.cases[-1], "failure")
        self.assertRaisesRegex(ValueError, "failure", self.reports)

    def test_malformed_evidence(self):
        output = self.cases[-1].find("system-out")
        original = output.text
        for bad in (
            original.replace("ready", "unknown"),
            original.replace('"verified": 1', '"verified": true'),
            original.replace("W affine dispatched", ""),
            original + "\nWARNING: ThreadSanitizer: data race",
        ):
            output.text = bad
            self.assertRaises(ValueError, self.reports)

    def test_sanitizer_stderr(self):
        ET.SubElement(self.cases[0], "system-err").text = (
            "ERROR: AddressSanitizer: heap-use-after-free"
        )
        self.assertRaisesRegex(ValueError, "failure", self.reports)

    def test_skip(self):
        case = self.cases[-1]
        ET.SubElement(case, "skipped", message="SKIP_RETURN_CODE=77")
        case.set("status", "notrun")
        self.assertRaisesRegex(ValueError, "invalid hardware skip", self.reports)
        self.q.update(
            stage="topology", reason="topology_unavailable", cores=0, verified=0
        )
        case.find("system-out").text = "VES " + json.dumps(self.q)
        self.reports()
        self.assertRaises(
            ValueError, audit["validate"], self.tests, self.cases, consumer, "required"
        )
        extra = ET.SubElement(case, "skipped", message="DISABLED")
        self.assertRaisesRegex(ValueError, "duplicate JUnit", self.reports)
        case.remove(extra)
        self.q.update(reason="insufficient_cores")
        case.find("system-out").text = "VES " + json.dumps(self.q)
        self.assertRaisesRegex(ValueError, "invalid hardware skip", self.reports)
        self.q.update(reason="topology_unavailable")
        case.find("system-out").text = "VES " + json.dumps(self.q)
        ET.SubElement(self.cases[0], "skipped")
        self.assertRaisesRegex(ValueError, "not passed", self.reports)


if __name__ == "__main__":
    unittest.main()
