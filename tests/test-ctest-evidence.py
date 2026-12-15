"""Exercise CTest success and failure controls against the evidence runner."""

import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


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
        wrapper = self.work / "wrapper.cmake"
        wrapper.write_text(
            'set(out "$ENV{SCHED_FLOW_TEST_EVIDENCE_DIR}/nested-test")\n'
            'file(MAKE_DIRECTORY "${out}")\n'
            'file(WRITE "${out}/suite.txt" "nested\\n")\n'
            'file(WRITE "${out}/configure.exit" "0\\n")\n'
            'execute_process(COMMAND "${CMAKE_COMMAND}" --build "not-a-build-directory"\n'
            '  RESULT_VARIABLE result ERROR_FILE "${out}/build.stderr")\n'
            'file(WRITE "${out}/build.exit" "${result}\\n")\n',
            encoding="utf-8",
        )
        test = f'add_test(mandatory "{CMAKE}" -P "{wrapper.as_posix()}")\n'
        code, outer, verdict = self.run_tests(test, "--child", "nested")
        self.assertEqual((code, outer), (1, "0"))
        self.assertIn(
            "missing or unsuccessful child build: nested", verdict["problems"]
        )


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]])
