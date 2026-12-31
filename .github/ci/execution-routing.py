"""Audit an installed routing run against a checkout-owned inventory."""

from collections import Counter
import json
import os
from pathlib import Path
import re
import shlex
import sys
import xml.etree.ElementTree as ET

BASE = """transfer-routing signature-routing provenance dynamic-routing
packing-discovery effect-routing site-routing arrival-routing launch-sharing
bulk-input public-routing nested-launch route-domains shared-fallback
select-routing probe-pair cleanup-routing exceptional-lifetime erased-failure
future-cancellation""".split()
PROGRAMS = BASE + [
    "vector-dispatch",
    "completion-positive",
    "retarget",
]
HEADERS = "execution.hpp execution-hosted.hpp execution-memory.hpp execution-extensions.hpp cpu.hpp".split()
CONTRACTS = Path(__file__).resolve().parents[2] / "tests/execution-v2/contracts"
PREFIX = "flow.execution.contract."
HARDWARE = {
    "probe-pair": ["V3 fixed dispatched", "V3 refill dispatched"],
    "vector-dispatch": ["W affine dispatched"],
}
REASONS = {
    "backend_unavailable": "platform",
    "affinity_unavailable": "affinity",
    "topology_unavailable": "topology",
    # A nonempty mask and a valid first group suffice for one worker.
    "bind_failed": "affinity",
    "mask_mismatch": "affinity",
    "unsupported_isa": "isa",
}
FACILITIES = {
    "signature_scheduler_t",
    "select",
    "register_probe_pair",
    "dispatch_on_vector",
    "enable_passive_domain",
}


def required():
    return {PREFIX + p for p in PROGRAMS} | {PREFIX + p + ".hardware" for p in HARDWARE}


def check(condition, message):
    if not condition:
        raise ValueError(message)


def validate(tests, results, consumer, policy):
    check(policy in ("auto", "required"), "unknown VES policy")
    expected = Counter(required())
    for label, names in (
        ("CTest", Counter(t["name"] for t in tests)),
        ("JUnit", Counter(t.get("name") for t in results)),
    ):
        check(
            names == expected,
            f"{label} missing {expected-names}, excess {names-expected}",
        )
    evidence = {}
    for test in tests:
        name = test["name"]
        program, _, mode = name.removeprefix(PREFIX).partition(".")
        args = ["--hardware", policy] if mode else []
        check(
            test["command"] == [str(consumer / program), *args], "wrong command " + name
        )
        props = {p["name"]: p["value"] for p in test.get("properties", [])}
        check(
            not any(
                props.get(k)
                for k in (
                    "DISABLED",
                    "WILL_FAIL",
                    "PASS_REGULAR_EXPRESSION",
                    "SKIP_REGULAR_EXPRESSION",
                )
            ),
            "overridden " + name,
        )
        check(
            props.get("SKIP_RETURN_CODE")
            == (77 if mode and policy == "auto" else None),
            "skip override " + name,
        )
        case = next(c for c in results if c.get("name") == name)
        check(
            all(
                len(case.findall(tag)) <= 1
                for tag in ("system-out", "system-err", "skipped")
            ),
            "duplicate JUnit field " + name,
        )
        output = case.findtext("system-out", "")
        stderr = case.findtext("system-err", "")
        check(
            case.find("failure") is None
            and case.find("error") is None
            and not re.search(
                r"(?:ERROR|WARNING|SUMMARY): .*Sanitizer|runtime error:|Unexpected exception|FATAL: .*Sanitizer",
                output + "\n" + stderr,
            ),
            "failure " + name,
        )
        skip = case.find("skipped")
        if mode:
            lines = [
                line[4:] for line in output.splitlines() if line.startswith("VES ")
            ]
            check(len(lines) == 1, "missing or duplicate VES result " + name)
            q = json.loads(lines[0])
            evidence[name] = q
            check(
                q["policy"] == policy
                and q["isa"] == "avx2"
                and q["workers"] == 1
                and all(
                    type(q[k]) is int
                    for k in ("allowed", "cores", "verified", "workers")
                )
                and q["allowed"] >= q["cores"] >= q["verified"] >= 0
                and q["cores"] <= 1,
                "bad qualification " + name,
            )
            if skip is not None:
                reason = q["reason"]
                check(
                    policy == "auto"
                    and case.get("status") == "notrun"
                    and skip.get("message") == "SKIP_RETURN_CODE=77"
                    and reason in REASONS
                    and REASONS[reason] == q["stage"]
                    and q["verified"] == 0
                    and q["cores"]
                    == int(
                        reason in ("bind_failed", "mask_mismatch", "unsupported_isa")
                    )
                    and (q["allowed"] == 0)
                    == (reason in ("backend_unavailable", "affinity_unavailable"))
                    and not any(m in output for m in HARDWARE[program]),
                    "invalid hardware skip " + name,
                )
                continue
            check(
                q["reason"] == "ready"
                and q["stage"] == "dispatch"
                and q["verified"] == 1
                and all(output.splitlines().count(m) == 1 for m in HARDWARE[program]),
                "incomplete dispatch " + name,
            )
        check(
            skip is None and case.get("status") == "run" and "SKIP" not in output,
            "not passed " + name,
        )
        check(
            "all tests passed" in output
            and re.search(r"\([1-9]\d* asserts in [1-9]\d* tests\)", output),
            "missing Boost.UT execution " + name,
        )
    return evidence


def manifest(data):
    execution = data["execution"]
    check(
        data["schema_version"] == 1
        and data["profile_revision"] == "1.1"
        and execution["language_profile"] == "portable"
        and execution["profile_basis"] == "WG21 N5050"
        and execution["profile_registry"] == "shared",
        "execution profile mismatch",
    )
    missing = FACILITIES - set(execution["facilities"])
    check(not missing, f"missing facilities {missing}")


def sources(consumer):
    pairs = [(p, CONTRACTS / (p + ".cpp")) for p in PROGRAMS]
    pairs.append(("erased-failure", CONTRACTS / "erased-failure-allocation.cpp"))
    pairs.extend(("header-" + h, consumer / (h + ".cc")) for h in HEADERS)
    return Counter(pairs)


def flags(args, compiler, san, label):
    check(Path(args[0]).resolve() == compiler, "compiler mismatch " + label)
    selected = [a for a in args if a.startswith("-fsanitize=")]
    check(
        selected == ([] if san == "none" else ["-fsanitize=" + san])
        and (
            san == "none"
            or {"-g1", "-fno-omit-frame-pointer", "-fno-sanitize-recover=all"}
            <= set(args)
        )
        and not any(
            a.startswith(("-fno-sanitize=", "-fsanitize-recover=")) for a in args
        ),
        "sanitizer flags " + label,
    )


def commands(rows, root, ut, compiler, standard, san, producer=False):
    consumer = root / "consumer"
    expected = sources(consumer)
    seen = Counter()
    modes = {"23": {"-std=c++23", "-std=c++2b"}, "26": {"-std=c++26", "-std=c++2c"}}[
        standard
    ]
    check(rows, "empty compilation database")
    for row in rows:
        directory = Path(row["directory"])
        args = row["arguments"] if "arguments" in row else shlex.split(row["command"])
        source = (directory / row["file"]).resolve()
        label = str(source)
        flags(args, compiler, san, label)
        mode = [a for a in args if a.startswith("-std=")]
        check(
            len(mode) == 1
            and mode[0] in modes
            and (directory / args[args.index("-c") + 1]).resolve() == source,
            "wrong language or source " + label,
        )
        if producer:
            continue
        includes = [
            (directory / args[i + 1]).resolve()
            for i, a in enumerate(args)
            if a == "-isystem"
        ]
        check(
            includes == [ut, root / "relocated/include"]
            and "-Werror" in args
            and not any(
                a.startswith(
                    (
                        "-I",
                        "-iquote",
                        "-idirafter",
                        "-include",
                        "@",
                        "-DFLOW_EXECUTION_CXX26_PACKS",
                        "-DFLOW_EXECUTION_STRICT_CXX26",
                        "-DFLOW_EXECUTION_PROFILE_PROBE",
                    )
                )
                or (a.startswith("-isystem") and a != "-isystem")
                for a in args
            ),
            "wrong mode or include path " + label,
        )
        obj = (directory / args[args.index("-o") + 1]).resolve()
        check(
            obj == (directory / row.get("output", obj)).resolve()
            and obj.is_relative_to(consumer / "CMakeFiles"),
            "object path " + label,
        )
        target = obj.relative_to(consumer / "CMakeFiles").parts[0]
        check(target.endswith(".dir"), "target mismatch " + label)
        seen[target[:-4], source] += 1
    if not producer:
        check(
            seen == expected,
            f"translation units missing {expected-seen}, excess {seen-expected}",
        )


def artifacts(report, root, compiler, san):
    prefix = root / "relocated"
    imports = set((report / "imports.txt").read_text().splitlines())
    check(
        any(p.endswith("/flow-config.cmake") for p in imports)
        and all(Path(p).resolve().is_relative_to(prefix) for p in imports),
        "foreign imported path",
    )
    deps = (report / "dependencies.txt").read_text()
    objects = set()
    installed = set()
    obj = None
    for line in deps.splitlines():
        if ": #deps " in line:
            obj = line.split(": #deps ")[0]
            objects.add(obj)
            check("(VALID)" in line, "stale object " + obj)
        elif line.strip():
            dep = (root / "consumer" / line.strip()).resolve()
            if dep.is_relative_to(prefix / "include/flow"):
                installed.add(obj)
            if (
                "flow" in dep.parts
                and dep.suffix in (".h", ".hpp")
                and not dep.is_relative_to(CONTRACTS)
            ):
                check(
                    dep.is_relative_to(prefix / "include")
                    or dep.is_relative_to(
                        Path(os.environ["FLOW_UT_INCLUDE"]).resolve()
                    ),
                    "foreign dependency " + str(dep),
                )
    expected = Counter(
        (target, source.name + ".o") for target, source in sources(root / "consumer")
    )
    actual = Counter(
        (Path(o).parts[1].removesuffix(".dir"), Path(o).name) for o in objects
    )
    check(
        actual == expected,
        f"dependency records missing {expected-actual}, excess {actual-expected}",
    )
    for obj in objects:
        if Path(obj).name != "erased-failure-allocation.cpp.o":
            check(obj in installed, "missing installed dependencies " + obj)
    links = Counter()
    for part in ("producer", "consumer"):
        for line in (report / (part + "-build.log")).read_text().splitlines():
            if " && " not in line or " -o " not in line:
                continue
            args = shlex.split(line.split(" && ")[1])
            if "-o" not in args:
                continue
            dest = args[args.index("-o") + 1]
            flags(args, compiler, san, dest)
            if part == "producer":
                if "libflow-execution-profile-registry.so" in dest:
                    links["registry"] += 1
                continue
            links[dest] += 1
            libs = [a for a in args if "libflow-" in a]
            check(libs and all(a in imports for a in libs), "foreign link " + dest)
            units = [a for a in args if a.endswith(".o")]
            check(
                all(
                    a in objects and a.startswith(f"CMakeFiles/{dest}.dir/")
                    for a in units
                )
                and Counter(Path(a).name for a in units)
                == Counter(
                    [dest + ".cpp.o"]
                    + (
                        ["erased-failure-allocation.cpp.o"]
                        if dest == "erased-failure"
                        else []
                    )
                ),
                "wrong link inputs " + dest,
            )
    check(links == Counter([*PROGRAMS, "registry"]), f"incomplete link records {links}")


def main():
    report, root = (Path(s).resolve() for s in sys.argv[1:])

    def read(name):
        return json.loads((report / name).read_text())

    cases = list(ET.parse(report / "result.xml").iter("testcase"))
    # Preserve the raw hardware evidence even when a later assertion fails.
    (report / "ves.jsonl").write_text(
        "".join(
            line[4:] + "\n"
            for c in cases
            for line in c.findtext("system-out", "").splitlines()
            if line.startswith("VES ")
        )
    )
    check((report / "ctest.status").read_text().strip() == "0", "CTest failed")
    manifest(read("features.json"))
    compiler = Path(os.environ["FLOW_ROUTE_COMPILER"]).resolve()
    san = os.environ["SANITIZER"]
    ut = Path(os.environ["FLOW_UT_INCLUDE"]).resolve()
    family = {"gcc": "GNU", "clang": "Clang"}[os.environ["FAMILY"]]
    for part in ("producer", "consumer"):
        (identity,) = (root / part / "CMakeFiles").glob("*/CMakeCXXCompiler.cmake")
        check(
            f'set(CMAKE_CXX_COMPILER_ID "{family}")' in identity.read_text(),
            part + " compiler mismatch",
        )
        producer = part == "producer"
        commands(
            read("producer-commands.json" if producer else "compile_commands.json"),
            root,
            ut,
            compiler,
            os.environ["STANDARD"],
            san,
            producer,
        )
    artifacts(report, root, compiler, san)
    evidence = validate(
        read("tests.json")["tests"],
        cases,
        root / "consumer",
        os.getenv("FLOW_VES_POLICY", "auto"),
    )
    (report / "ves.json").write_text(json.dumps(evidence, indent=2))
    print(len(PROGRAMS), "mandatory programs passed", evidence)


if __name__ == "__main__":
    main()
