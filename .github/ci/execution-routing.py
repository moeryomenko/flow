"""Verify the routing and provenance contracts against the relocated installation."""
from collections import Counter
import json
import os
from pathlib import Path
import shlex
import sys
import xml.etree.ElementTree as ET


def required():
    return {"flow.execution.contract.transfer-routing",
            "flow.execution.contract.signature-routing",
            "flow.execution.contract.provenance",
            "flow.execution.contract.dynamic-routing",
            "flow.execution.contract.packing-discovery",
            "flow.execution.contract.effect-routing",
            "flow.execution.contract.site-routing",
            "flow.execution.contract.arrival-routing",
            "flow.execution.contract.launch-sharing",
            "flow.execution.contract.bulk-input",
            "flow.execution.contract.public-routing",
            "flow.execution.contract.nested-launch",
            "flow.execution.contract.route-domains",
            "flow.execution.contract.shared-fallback"}


def validate(tests, results):
    errors = []
    registered = Counter(t["name"] for t in tests)
    seen = Counter(c.get("name") for c in results)
    if set(registered) != required() or set(seen) != required():
        errors.append("unexpected test selection")
    for name in sorted(required()):
        if registered[name] != 1 or seen[name] != 1:
            errors.append("missing or duplicate " + name)
            continue
        test = next(t for t in tests if t["name"] == name)
        props = {p["name"]: p["value"] for p in test.get("properties", [])}
        if any(props.get(k) for k in (
                "DISABLED", "WILL_FAIL", "PASS_REGULAR_EXPRESSION",
                "SKIP_REGULAR_EXPRESSION", "SKIP_RETURN_CODE")):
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
    manifest = json.loads((report / "features.json").read_text())
    if manifest["execution"]["language_profile"] != "portable":
        errors.append("execution profile mismatch")
    checked = Counter()
    for cmd in json.loads((report / "compile_commands.json").read_text()):
        args = shlex.split(cmd["command"])
        flags = [arg for arg in args if arg.startswith("-std=")]
        includes = [Path(args[i + 1]).resolve() for i, arg in enumerate(args)
                    if arg == "-isystem"]
        extra = any(arg.startswith(("-I", "-iquote", "-idirafter"))
                    or (arg.startswith("-isystem") and arg != "-isystem")
                    for arg in args)
        defines = {arg.removeprefix("-D").split("=")[0] for arg in args}
        incompatible = {"FLOW_EXECUTION_CXX26_PACKS", "FLOW_EXECUTION_STRICT_CXX26",
                        "FLOW_EXECUTION_PROFILE_PROBE"}
        sanitizers = [arg for arg in args if arg.startswith("-fsanitize=")]
        if (len(flags) != 1 or flags[0] not in {"-std=c++" + v for v in mode}
                or extra or includes != [Path(os.environ["FLOW_UT_INCLUDE"]).resolve(),
                                         (root / "relocated/include").resolve()]
                or defines & incompatible
                or sanitizers != ([] if san == "none" else ["-fsanitize=" + san])):
            errors.append("wrong mode or include path " + cmd["file"])
        checked[Path(cmd["file"]).name] += 1
    sources = Counter(name.rsplit(".", 1)[-1] + ".cpp" for name in required())
    if checked != sources:
        errors.append("expected one compilation per routing contract")
    if errors:
        sys.exit("\n".join(errors))
    print(len(required()), "required contracts passed")


if __name__ == "__main__":
    main()
