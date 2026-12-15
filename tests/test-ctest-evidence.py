"""Exercise CTest success and failure controls against the evidence runner."""

import importlib.util
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
import xml.etree.ElementTree as ET


CMAKE, CTEST = sys.argv[1:3]
RUNNER = Path(__file__).with_name("ctest-evidence.py")


class EvidenceControls(unittest.TestCase):
    def setUp(self):
        scratch = tempfile.TemporaryDirectory()
        self.addCleanup(scratch.cleanup)
        self.work = Path(scratch.name)
        self.output = self.work / "evidence"
        self.keep = f'add_test(other "{CMAKE}" -E true)\n'
        self.required = f'add_test(mandatory "{CMAKE}" -E true)\n'

    def run_tests(self, cases, *options):
        (self.work / "CTestTestfile.cmake").write_text(cases, encoding="utf-8")
        result = subprocess.run(
            [
                sys.executable,
                "-B",
                str(RUNNER),
                "--ctest",
                CTEST,
                "--build-dir",
                str(self.work),
                "--output",
                str(self.output),
                *options,
            ],
            check=False,
            capture_output=True,
            text=True,
        )
        outer_exit = (self.output / "ctest.exit").read_text(encoding="utf-8").strip()
        verdict = json.loads((self.output / "verdict.json").read_text(encoding="utf-8"))
        return result.returncode, outer_exit, verdict

    def test_complete(self):
        code, outer, verdict = self.run_tests(
            self.keep + self.required, "--require", "mandatory"
        )
        self.assertEqual((code, outer, verdict["problems"]), (0, "0", []))
        self.assertEqual(set(verdict["cases"]), {"mandatory", "other"})

    def test_missing_registration(self):
        inventory = self.work / "required.txt"
        inventory.write_text("mandatory\n", encoding="utf-8")
        code, outer, verdict = self.run_tests(
            self.keep, "--require-file", str(inventory)
        )
        self.assertEqual((code, outer), (1, "0"))
        self.assertIn("missing registration: mandatory", verdict["problems"])

    def test_empty_selection(self):
        code, outer, verdict = self.run_tests(self.required, "--filter", "^absent$")
        self.assertNotEqual(outer, "0")
        self.assertEqual(code, 1)
        self.assertIn("empty CTest selection", verdict["problems"])

    def test_empty_report_even_when_ctest_exit_is_zero(self):
        code, _, _ = self.run_tests(self.required, "--filter", "^absent$")
        self.assertEqual(code, 1)
        (self.output / "ctest.exit").write_text("0\n", encoding="utf-8")
        spec = importlib.util.spec_from_file_location("ctest_evidence", RUNNER)
        audit = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(audit)
        self.assertIn("empty CTest selection", audit.verify(self.output)["problems"])

    def skip_test(self):
        script = self.work / "skip.cmake"
        script.write_text("cmake_language(EXIT 77)\n", encoding="utf-8")
        return (
            f'add_test(mandatory "{CMAKE}" -P "{script.as_posix()}")\n'
            "set_tests_properties(mandatory PROPERTIES SKIP_RETURN_CODE 77)\n"
        )

    def test_mandatory_skip(self):
        code, outer, verdict = self.run_tests(
            self.keep + self.skip_test(), "--require", "mandatory"
        )
        self.assertEqual((code, outer), (1, "0"))
        self.assertIn("unexpected skip: mandatory", verdict["problems"])

    def test_allowed_skip(self):
        reason = "Optional facility outside the selected profile"
        code, outer, verdict = self.run_tests(
            self.keep + self.skip_test(), "--allow-skip", "mandatory", reason
        )
        self.assertEqual((code, outer), (0, "0"))
        self.assertEqual(
            verdict["cases"]["mandatory"], {"status": "skipped", "reason": reason}
        )

    def test_missing_child_report(self):
        script = self.work / "pass.cmake"
        script.write_text("cmake_language(EXIT 0)\n", encoding="utf-8")
        test = f'add_test(mandatory "{CMAKE}" -Devidence_suite=nested -P "{script.as_posix()}")\n'
        code, outer, verdict = self.run_tests(test)
        self.assertEqual((code, outer), (1, "0"))
        self.assertIn("missing child report: nested", verdict["problems"])

    def test_child_build_error_even_when_wrapper_exits_zero(self):
        child = self.work / "build.cmake"
        child.write_text(
            "cmake_minimum_required(VERSION 4.4)\n"
            f'include("{RUNNER.with_name("CTestEvidence.cmake").as_posix()}")\n'
            f'set(work_dir "{(self.work / "child-build").as_posix()}")\n'
            f'set(ctest "{CTEST}")\n'
            'set(run_id "test")\n'
            'set(config "")\n'
            'begin_test_evidence(nested "unused")\n'
            "record_expected_tests(child-case)\n"
            'record_command(configure "${CMAKE_COMMAND}" -E true)\n'
            'build_with_evidence("${work_dir}")\n',
            encoding="utf-8",
        )
        wrapper = self.work / "wrapper.cmake"
        wrapper.write_text(
            f'execute_process(COMMAND "${{CMAKE_COMMAND}}" -P "{child.as_posix()}"\n'
            "  RESULT_VARIABLE result)\n"
            "if(result EQUAL 0)\n"
            '  message(FATAL_ERROR "The failing build unexpectedly returned zero")\n'
            "endif()\n",
            encoding="utf-8",
        )
        test = f'add_test(mandatory "{CMAKE}" -P "{wrapper.as_posix()}")\n'
        code, outer, verdict = self.run_tests(test, "--child", "nested")
        self.assertEqual((code, outer), (1, "0"))
        self.assertIn(
            "missing or unsuccessful child build: nested", verdict["problems"]
        )
        nested = self.output / "children" / "nested-test"
        self.assertNotEqual((nested / "build.exit").read_text().strip(), "0")
        self.assertTrue((nested / "registered.log").exists())
        self.assertEqual((nested / "required-tests.txt").read_text(), "child-case\n")
        case = ET.parse(nested / "ctest-not-run.xml").find("testcase")
        self.assertEqual(case.attrib, {"name": "child-case", "status": "notrun"})
        self.assertIn("build failed", case.find("skipped").get("message"))
        self.assertFalse((nested / "ctest" / "results.xml").exists())


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]])
