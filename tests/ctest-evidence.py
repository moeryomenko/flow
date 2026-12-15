"""Run CTest and verify registrations, case results and nested evidence."""

import argparse
import json
import os
from pathlib import Path
import subprocess
import sys
import xml.etree.ElementTree as ET


def write_json(path, value):
    path.write_text(json.dumps(value, indent=2) + "\n", encoding="utf-8")


def run_command(output, phase, command, env):
    write_json(output / f"{phase}.argv.json", command)
    with (output / f"{phase}.log").open("wb") as stdout, (
        output / f"{phase}.stderr"
    ).open("wb") as stderr:
        try:
            code = subprocess.run(
                command, env=env, stdout=stdout, stderr=stderr
            ).returncode
        except OSError as error:
            stderr.write(str(error).encode())
            code = 127
    (output / f"{phase}.exit").write_text(f"{code}\n", encoding="utf-8")


def read_json(path):
    return json.loads(path.read_text(encoding="utf-8"))


def verify(output):
    problems = []
    expected = read_json(output / "expected.json")
    try:
        registrations = read_json(output / "registered.log")["tests"]
        registered = [case["name"] for case in registrations]
    except (OSError, KeyError, TypeError, ValueError) as error:
        problems.append(f"missing or invalid registration report: {error}")
        registrations, registered = [], []
    try:
        results = ET.parse(output / "results.xml").findall(".//testcase")
    except (OSError, ET.ParseError) as error:
        problems.append(f"missing or invalid CTest JUnit: {error}")
        results = []

    cases = {}
    for result in results:
        name = result.attrib["name"]
        if name in cases:
            problems.append(f"duplicate result: {name}")
        if result.find("skipped") is not None:
            reason = expected["allowed_skips"].get(name)
            if not reason or name in expected["required"]:
                problems.append(f"unexpected skip: {name}")
            cases[name] = {"status": "skipped", "reason": reason}
        elif result.attrib.get("status") != "run" or any(
            result.find(tag) is not None for tag in ("failure", "error")
        ):
            cases[name] = {"status": "failed"}
            problems.append(f"test failed: {name}")
        else:
            cases[name] = {"status": "passed"}

    if not registered or not cases:
        problems.append("empty CTest selection")
    if len(registered) != len(set(registered)):
        problems.append("duplicate test registration")
    expected_cases = set(expected["required"]) | expected["allowed_skips"].keys()
    for name in sorted(expected_cases - set(registered)):
        problems.append(f"missing registration: {name}")
    for name in sorted(set(registered) - cases.keys()):
        problems.append(f"missing test result: {name}")
    for name in sorted(cases.keys() - set(registered)):
        problems.append(f"unregistered test result: {name}")
    for phase in ("registered", "ctest"):
        path = output / f"{phase}.exit"
        if not path.is_file() or path.read_text(encoding="utf-8").strip() != "0":
            problems.append(f"missing or unsuccessful {phase} exit status")

    reports = {}
    for marker in (output / "children").glob("*/suite.txt"):
        name = marker.read_text(encoding="utf-8").strip()
        if name in reports:
            problems.append(f"duplicate child report: {name}")
        reports[name] = marker.parent
        child = marker.parent / "ctest"
        for phase in ("configure", "build"):
            status = marker.parent / f"{phase}.exit"
            if (
                not status.is_file()
                or status.read_text(encoding="utf-8").strip() != "0"
            ):
                problems.append(f"missing or unsuccessful child {phase}: {name}")
        if not (child / "expected.json").is_file():
            problems.append(f"missing child CTest evidence: {name}")
        else:
            problems.extend(f"{name}: {item}" for item in verify(child)["problems"])
    expected_children = set(expected["children"])
    for registration in registrations:
        for argument in registration.get("command", []):
            if argument.startswith("-Devidence_suite="):
                expected_children.add(argument.removeprefix("-Devidence_suite="))
    for name in sorted(expected_children - reports.keys()):
        problems.append(f"missing child report: {name}")
    return {"problems": problems, "cases": cases}


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--ctest", default="ctest")
    parser.add_argument("--build-dir", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--config")
    parser.add_argument("--filter")
    parser.add_argument("--require", action="append", default=[])
    parser.add_argument("--require-file", type=Path, action="append", default=[])
    parser.add_argument("--allow-skip", action="append", nargs=2, default=[])
    parser.add_argument("--child", action="append", default=[])
    args = parser.parse_args(argv)
    required = set(args.require)
    for path in args.require_file:
        required.update(
            name for name in path.read_text(encoding="utf-8").splitlines() if name
        )
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    command = [args.ctest, "--test-dir", str(args.build_dir.resolve())]
    if args.config:
        command.extend(("-C", args.config))
    if args.filter:
        command.extend(("-R", args.filter))
    write_json(
        output / "expected.json",
        {
            "required": sorted(required),
            "allowed_skips": dict(args.allow_skip),
            "children": args.child,
        },
    )
    env = dict(os.environ, SCHED_FLOW_TEST_EVIDENCE_DIR=str(output / "children"))
    run_command(output, "registered", command + ["--show-only=json-v1"], env)
    run_command(
        output,
        "ctest",
        command
        + [
            "--no-tests=error",
            "--output-on-failure",
            "--output-junit",
            str(output / "results.xml"),
        ],
        env,
    )
    verdict = verify(output)
    write_json(output / "verdict.json", verdict)
    for problem in verdict["problems"]:
        print(problem, file=sys.stderr)
    return int(bool(verdict["problems"]))


if __name__ == "__main__":
    sys.exit(main())
