"""Reject incomplete test and benchmark artifacts before publication."""
import csv
import json
import math
from pathlib import Path
import resource
import shlex
import shutil
import signal
import subprocess
import statistics
import sys
import xml.etree.ElementTree as ET

SUITES = {
    "source": {"flow-queue", "flow-static-queue", "flow-static-queue-noalloc",
               "flow.queue.public",
               "flow.queue.deterministic", "flow.queue.model"},
    "smoke": {"flow.queue.count-parent", "flow.queue.count-commit",
              "flow.queue.benchmark-smoke"},
    "installed": {"flow.queue.public", "flow-static-queue", "flow-static-queue-noalloc"},
}


def require(condition, message):
    if not condition:
        raise SystemExit(message)


def suite(file, name):
    root = ET.parse(file).getroot()
    cases = root.findall("testcase")
    names = {case.get("name") for case in cases}
    require(names == SUITES[name] and len(cases) == len(names),
            f"Unexpected {name} test set: {sorted(names)}")
    for case in cases:
        require(case.get("status") == "run" and
                not any(case.find(tag) is not None for tag in ("failure", "skipped", "error")),
                f"Test missing or unsuccessful: {case.get('name')}")
    print(f"{name}: verified {len(cases)} passing tests")


def output(*args):
    return subprocess.check_output(args, text=True)


def check_flags(command, sanitizer):
    tokens = shlex.split(command)
    selected = [s for s in tokens if s.startswith("-fsanitize=")]
    require(selected == (["-fsanitize=" + sanitizer] if sanitizer else [])
            and not any(s.startswith("-fno-sanitize=") for s in tokens),
            f"Wrong sanitizer: {command}")


def static_checks(directory, db, sanitizer):
    result = {}
    regular = "flow-static-queue"
    guard = regular + "-noalloc"
    for target, sources in (
        (regular, ["static-queue.cpp", "static-threaded.cpp"]),
        (guard, ["static-queue.cpp", "static-queue-noalloc.cpp", "erased-allocation.cpp"]),
    ):
        entries = [c for c in db if f"CMakeFiles/{target}.dir/" in c["output"]]
        require(sorted(Path(c["file"]).name for c in entries) == sorted(sources),
                f"Wrong static sources for {target}")
        profile = sanitizer if target == regular else ""
        link = output("ninja", "-C", directory, "-t", "commands", target).splitlines()[-1]
        check_flags(link, profile)
        require(("erased-allocation.cpp.o" in link) == (target == guard) and
                "allow-multiple-definition" not in link and "muldefs" not in link,
                f"Unsafe link command: {link}")
        evidence = {}
        for entry in entries:
            src = Path(entry["file"]).name
            cmd = entry["command"]
            check_flags(cmd, profile)
            require("-fno-exceptions" in cmd and "-DTEST_WITHOUT_EXCEPTIONS" in cmd,
                    f"Missing static configuration: {cmd}")
            obj = Path(entry["directory"]) / entry["output"]
            require(obj.name in link, f"Object missing from link: {obj}")
            defined = output("nm", "-C", "--defined-only", obj)
            undefined = output("nm", "-u", obj)
            owns_guard = src == "erased-allocation.cpp"
            for op in ("new", "delete"):
                require((f" T operator {op}(" in defined) == owns_guard,
                        f"Unexpected operator {op} ownership in {obj}")
            if profile == "thread":
                require("-DFLOW_QUEUE_REQUIRE_TSAN=1" in cmd and
                        all("__tsan_" + x in undefined for x in ("init", "read", "write")),
                        f"Missing TSan instrumentation in {obj}")
            else:
                require("__tsan_" not in undefined, f"Unexpected TSan calls in {obj}")
            evidence[src] = dict(tsan="__tsan_init" in undefined, allocation_guard=owns_guard)
        result[target] = dict(sanitizer=profile or "none", objects=evidence)
    tests = json.loads(output("ctest", "--test-dir", directory, "--show-only=json-v1",
                              "-R", f"^{guard}$"))["tests"]
    require(len(tests) == 1 and tests[0]["name"] == guard, "Missing noalloc executable")
    exe = tests[0]["command"][0]
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    probe = subprocess.run([exe, "--probe-new"], timeout=10)
    require(probe.returncode == -signal.SIGABRT, f"Guard failed: {exe} ({probe.returncode})")
    result[guard]["probe_new"] = "SIGABRT"
    return result


def package(out, root):
    prefix = Path(out) / "moved"
    header = Path("include/flow/ext/queue.hpp")
    require((prefix / header).read_bytes() == (Path(root) / header).read_bytes(),
            "Relocated queue.hpp differs from source")
    forbidden = ("FLOW_QUEUE_PROBES", "queue-protocol", "boost/ut.hpp", "Python3::",
                 "-fsanitize=", "-Werror", str(Path(root) / "include"), str(Path(out)))
    for path in prefix.rglob("*"):
        require(path.name not in {"probes.hpp", "queue-ut.cpp", "queue-protocol"}
                and path.suffix != ".py", f"Private artifact installed: {path}")
        if path.suffix == ".cmake":
            contents = path.read_text()
            for item in forbidden:
                require(item not in contents, f"Unexpected export in {path}: {item}")


def flags(out, sanitizer, root):
    checks = {}
    for subdir, expected in (("build", 2), ("consumer", 1)):
        db = json.loads((Path(out) / subdir / "compile_commands.json").read_text())
        commands = [c["command"] for c in db if Path(c["file"]).name == "queue-ut.cpp"]
        require(len(commands) == expected, f"Unexpected {subdir} test targets")
        if subdir == "build":
            if not sanitizer:
                bench = [c["command"] for c in db if c["file"].endswith("/queue-protocol/bench.cpp")]
                require(len(bench) == 4 and all("-fsanitize" not in cmd and "-DNDEBUG" in cmd
                                                for cmd in bench), "Expected four Release variants")
                with (Path(out) / "reports/environment.txt").open("a", encoding="utf-8") as log:
                    for command in bench:
                        print("benchmark_command=" + command, file=log)
            native = [c["command"] for c in db if c["file"].endswith("/consumer/queue.cpp")]
            require(len(native) == 1, "Missing native queue consumer")
            commands.extend(native)
        checks[subdir] = static_checks(Path(out) / subdir, db, sanitizer)
        for cmd in commands:
            check_flags(cmd, sanitizer)
        commands.extend(c["command"] for c in db if "CMakeFiles/flow-static-queue" in c["output"])
        for cmd in commands:
            if subdir == "consumer":
                require(str(Path(out) / "moved/include") in cmd and
                        str(Path(root) / "include") not in cmd and "FLOW_QUEUE_PROBES" not in cmd,
                        f"Consumer did not use only installed Flow: {cmd}")
    reports = Path(out) / "reports"
    (reports / "static-checks.json").write_text(json.dumps(checks, indent=2) + "\n")
    (reports / "static-summary.md").write_text(
        f"### Static queue · {sanitizer or 'Release'}\n\n"
        "Source and relocated builds verified. Both static objects checked. "
        "Independent operator new probes produced SIGABRT in both builds.\n")
    print("Verified compile flags, object symbols, link commands, allocation guards and headers")


def benchmark(folder, rounds, dest):
    runs = list(Path(folder).glob("run-*"))
    require(len(runs) == 1, "Expected exactly one fresh benchmark run")
    run = runs[0]
    rounds = int(rounds)
    require(rounds >= 2, "Too few rounds")
    variants = ("parent", "wrap", "arm", "commit")
    cases = {(0, 0, 1, 400000), (0, 0, 3, 400000), (1, 1, 1, 20000),
             (1, 1, 3, 30000), (2, 2, 3, 30000), (2, 2, 64, 60000),
             (2, 1, 3, 30000), (1, 2, 3, 30000)}

    def rows(name):
        with (run / name).open(newline="", encoding="utf-8") as file:
            for row in csv.DictReader(file):
                yield tuple(int(row[x]) for x in ("P", "C", "K", "N")), row

    raw = {}
    for case, row in rows("raw.csv"):
        key = case, row["variant"], int(row["round"])
        wall, cpu = float(row["wall_ns"]), float(row["cpu_ns"])
        require(key not in raw and math.isfinite(wall) and wall > 0 and
                math.isfinite(cpu) and cpu >= 0, f"Bad sample {key}")
        raw[key] = wall, cpu
    ids = range(1, rounds + 1)
    require(set(raw) == {(c, v, i) for c in cases for v in variants for i in ids},
            "Incomplete benchmark matrix")
    lines = [f"### Queue comparison · {rounds} paired rounds",
             "", "Wall ns per transfer. Positive change means slower.",
             "", "| P × C | K | Parent | Wrap | Arm | Commit | Change | Q1 … Q3 |",
             "|---|---:|---:|---:|---:|---:|---:|---:|"]
    for case, row in rows("summary.csv"):
        require(case in cases and int(row["rounds"]) == rounds, "Unexpected summary row")
        cases.remove(case)
        costs = {}
        for j, metric in enumerate(("wall_ns", "cpu_ns")):
            for v in variants:
                costs[f"{v}_{metric}"] = statistics.median(raw[case, v, i][j] for i in ids)
        diff = [100 * (raw[case, "commit", i][0] / raw[case, "parent", i][0] - 1)
                for i in ids]
        q1, med, q3 = statistics.quantiles(diff, n=4, method="inclusive")
        costs.update(paired_delta_pct=med, q1_pct=q1, q3_pct=q3)
        for key, value in costs.items():
            require(math.isfinite(value) and math.isclose(value, float(row[key])),
                    f"Summary mismatch {case} {key}")
        p, c, k, _ = case
        label = f"{p} × {c}" if p else "Serial"
        times = " | ".join(f"{costs[v + '_wall_ns']:.2f}" for v in variants)
        lines.append(f"| {label} | {k} | {times} | {med:+.2f}% | {q1:+.2f} … {q3:+.2f}% |")
    require(not cases, "Missing summary rows")
    dest = Path(dest)
    dest.mkdir()
    for filename in ("raw.csv", "summary.csv"):
        shutil.copyfile(run / filename, dest / filename)
    (dest / "summary.md").write_text("\n".join(lines) + "\n", encoding="utf-8")
    print(f"Verified {len(raw)} samples and 8 summaries")


if __name__ == "__main__":
    {"suite": suite, "flags": flags, "package": package, "benchmark": benchmark}[sys.argv[1]](*sys.argv[2:])
