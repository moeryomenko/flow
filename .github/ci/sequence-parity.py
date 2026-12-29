"""Reject missing, disabled, inverted or skipped contracts, including EX-102."""
from collections import Counter
import json
import os
from pathlib import Path
import re
import sys
import xml.etree.ElementTree as ET


def required():
    ids = {f"P{p}-{i:02}" for p, count in enumerate([7, 13, 10])
           for i in range(1, count + 1)}
    ids |= {f"EX-{i:03}" for i in [
        28, 36, 37, 39, 47, 48, 50, 52, 53, 69, 70, 71, 75, 76, 81, 82,
        83, 85, 88, 89, 93, 94, 97, 98, 101, 102]}
    return ({f"flow.parity.{i}" for i in ids}
            | {f"flow.oracle.domain-{n}" for n in [
                31, 32, 33, 34, 35, 36, 63, 64, 65, 66, 67, 127, 128, 129]}
            | {"flow.oracle.discovery"}
            | {"flow.execution.contract." + s for s in [
                "flatten", "flatten-ack", "flatten-compose", "p0-scheduler"]})


def validate(tests, results):
    errors = []
    registered = Counter(t["name"] for t in tests)
    seen = Counter(c.get("name") for c in results)
    for name in sorted(required()):
        if registered[name] != 1 or seen[name] != 1:
            errors.append("missing or duplicate " + name)
            continue
        test = next(t for t in tests if t["name"] == name)
        props = {p["name"]: p["value"] for p in test.get("properties", [])}
        if any(props.get(k) for k in (
                "DISABLED", "WILL_FAIL", "PASS_REGULAR_EXPRESSION")):
            errors.append("overridden " + name)
        case = next(c for c in results if c.get("name") == name)
        if case.get("status") != "run" or any(
                case.find(k) is not None for k in ("failure", "error", "skipped")):
            errors.append("not passed " + name)
    return errors


def main():
    report, root = map(Path, sys.argv[1:])
    errors = validate(json.loads((report / "tests.json").read_text())["tests"],
                      list(ET.parse(report / "result.xml").iter("testcase")))
    identity, = (root / "consumer/CMakeFiles").glob("*/CMakeCXXCompiler.cmake")
    family = {"gcc": "GNU", "clang": "Clang"}[os.environ["FAMILY"]]
    if f'set(CMAKE_CXX_COMPILER_ID "{family}")' not in identity.read_text():
        errors.append("compiler mismatch")
    mode = {"23": {"23", "2b"}, "26": {"26", "2c"}}[os.environ["STANDARD"]]
    san = os.environ["SANITIZER"]
    checked = 0
    for cmd in json.loads((report / "compile_commands.json").read_text()):
        line = cmd["command"]
        flags = re.findall(r"-std=c[+][+](\w+)", line)
        # The portable consumer intentionally links a C++23 peer in both modes.
        expected = {"23", "2b"} if Path(cmd["file"]).name == "peer.cpp" else mode
        if (not flags or flags[-1] not in expected or str(root / "relocated") not in line
                or str(Path.cwd() / "include") in line
                or (san != "none" and "-fsanitize=" + san not in line)):
            errors.append("wrong mode or include path " + cmd["file"])
        checked += 1
    if not checked:
        errors.append("missing compile commands")
    if errors:
        sys.exit("\n".join(errors))
    print(len(required()), "required contracts passed")


if __name__ == "__main__":
    main()
