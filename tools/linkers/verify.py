#!/usr/bin/env python3
"""Check Flow linker presets from the root of a native Linux checkout. Python >= 3.10."""
import argparse
import os
import json
import xml.etree.ElementTree as ET
from pathlib import Path
import re
import shlex
import shutil
import subprocess as sp
import sys
import tempfile
import tarfile

import profiles as pf
import profile_build as pb

os.environ["LC_ALL"] = "C"


def require(ok, message):
    if not ok:
        raise SystemExit(message)


def failure_kind(text):
    if re.search(r"(?:ERROR|WARNING|SUMMARY): \w+Sanitizer:|runtime error:|AddressSanitizer:DEADLYSIGNAL", text):
        return "sanitizer"
    if re.search(r"\*\*\*Timeout|Timeout \(", text):
        return "ctest-timeout"
    if re.search(r"undefined (?:reference|symbol).*__(?:wrap|real)_", text):
        return "symbol-wrap"
    if re.search(r"Boost.UT headers are required|Could not find a package configuration file", text):
        return "dependency"
    if re.search(r"\.so[^: ]*: undefined symbol:", text):
        return "runtime-loader"
    if re.search(r"undefined reference|undefined symbol|ld returned|linker command failed|ld\.bfd:|mold: error|wild: error", text):
        return "link"
    if re.search(r":\d+:\d+: (?:fatal )?error:", text):
        return "compile"
    return "command"


def run(*argv, capture=False, expected=0):
    cmd = [str(x) for x in argv]
    print("+", shlex.join(cmd), flush=True)
    proc = sp.run(cmd, stdout=sp.PIPE, stderr=sp.PIPE if capture else sp.STDOUT,
                  text=True, errors="replace")
    if not capture or proc.returncode != expected:
        print(proc.stdout, end="", flush=True)
    if proc.stderr:
        print(proc.stderr, file=sys.stderr)
    if expected and proc.returncode == expected and (proc.stdout or proc.stderr):
        raise RuntimeError(f"unexpected negative control diagnostic: {proc.stdout}{proc.stderr or ''}")
    if proc.returncode != expected:
        text = proc.stdout + (proc.stderr or "")
        kind = failure_kind(text)
        error = pf.Blocked if pf.is_blocked(text) or kind == "dependency" else RuntimeError
        raise error(f"{kind}: exit {proc.returncode}, expected {expected}: {shlex.join(cmd)}")
    if expected:
        print(f"Expected negative control status {proc.returncode}")
    return proc.stdout


def marker(elf, linker):
    comments = run("readelf", "-p", ".comment", elf, capture=True)
    if linker == "bfd":
        require(not re.search(r"(?i)\b(?:mold|wild|lld|gold)\s+(?:version\s+)?v?\d+\.", comments),
                f"{elf}: conflicting linker signature for BFD")
        return
    match = re.search(rf"\b{linker}\s+(?:version\s+)?v?[0-9]+\.[0-9][^\n]*", comments, re.I)
    require(match, f"{elf}: missing {linker} signature in .comment, identity unconfirmed")
    print(match[0])


PAIRS = tuple(f"{cc}-{ld}" for cc in ("gcc", "clang") for ld in ("bfd", "mold", "wild"))


def settings(pair):
    family, linker = pair.split("-")
    compiler = {"gcc": "g++", "clang": "clang++"}[family]
    selector = "--ld-path=wild" if pair == "clang-wild" else "-fuse-ld=" + linker
    executable = {"mold": "ld.mold", "wild": "wild", "bfd": "ld.bfd"}[linker]
    return compiler, linker, selector, executable


def preset_args(pair):
    if pair.endswith("-bfd"):
        return ["--preset", pair.split("-")[0], "-DCMAKE_LINKER_TYPE:STRING=BFD"]
    return ["--preset", pair]


def driver_probe(b, pair):
    compiler, linker, flag, _ = settings(pair)
    src, exe = b / "driver.cpp", b / "driver"
    src.write_text("int main() { return 0; }\n")
    argv = [compiler, flag, str(src), "-o", str(exe)]
    if linker == "bfd":
        argv.append("-Wl,-v")
    proc = sp.run(argv, text=True, stdout=sp.PIPE, stderr=sp.STDOUT)
    (b / "driver.log").write_text(shlex.join(argv) + "\n" + proc.stdout)
    require(proc.returncode == 0, f"{pair}: driver probe failed, see {b}/driver.log\n{proc.stdout}")
    if linker == "bfd":
        require(re.search(r"(?m)^GNU ld\b", proc.stdout), f"{pair}: GNU ld was not identified")
    marker(exe, linker)
    run(exe)


def check_selector(line, expected):
    selectors = [arg for arg in shlex.split(line)
                 if arg.startswith(("-fuse-ld=", "--ld-path="))]
    require(selectors == [expected], f"expected {expected}, found {selectors}: {line}")
    return True


def check_executable_command(build, relative, flag, family="gcc", profile="base"):
    commands = run("ninja", "-C", build, "-t", "commands", relative, capture=True)
    links = []
    for line in commands.splitlines():
        # Only tokenize candidate lines. Ninja may also emit unrelated shell recipes.
        if relative not in line or " -o " not in line:
            continue
        args = shlex.split(line)
        if any(x == "-o" and args[i+1] == relative for i, x in enumerate(args[:-1])):
            links.append(line)
    require(len(links) == 1, f"missing or ambiguous link recipe for {relative}")
    check_selector(links[0], flag)
    pb.check_options(shlex.split(links[0]), family, profile)
    (build / "link-command.txt").write_text(links[0] + "\n")


def verify_ctest(b):
    catalog = b / "registered.json"
    junit = b / "results.xml"
    catalog.write_text(run("ctest", "--test-dir", b, "--show-only=json-v1", capture=True))
    run("cmake", f"-Dcatalog={catalog}", "-P", ".github/ci/check-packages.cmake")
    required = {"flow.installed-consumer", "flow.static-installed-consumer",
                "flow.execution.installed-consumer", "flow.execution.registry-lifetime",
                "flow.execution.registry-selection", "flow.execution.profile-dso-compatible",
                "flow.execution.profile-dso-live-compatible", "flow.execution.profile-dso-reload-compatible",
                "flow.execution.parallel-backend.faults", "flow.owner-free-lifetime"}
    required.update({"flow.erased", "flow.cleanup"})
    required.update(Path("tests/package-required.txt").read_text().splitlines())
    registered = {t["name"] for t in json.loads(catalog.read_text())["tests"]}
    require(required <= registered, f"missing linker checks: {required - registered}")
    run("ctest", "--test-dir", b, "--no-tests=error", "--output-on-failure",
        "--output-junit", junit)
    passed = {t.get("name") for t in ET.parse(junit).iter("testcase")
              if t.get("status", "run") == "run" and
              all(t.find(x) is None for x in ("skipped", "failure", "error"))}
    require(registered == passed, f"JUnit differs from registration: {registered ^ passed}")


def nodelete(elf, want):
    dynamic = run("readelf", "-dW", elf, capture=True)
    present = bool(re.search(r"\(FLAGS_1\)[^\n]*\bNODELETE\b", dynamic))
    require(present == want, f"{elf}: got NODELETE={present}, expected {want}")


def check_cache(cache, linker):
    require(re.search(rf"^CMAKE_LINKER_TYPE:[^=]+={linker.upper()}$", cache.read_text(), re.M),
            f"{cache}: expected CMAKE_LINKER_TYPE={linker.upper()}")


def direct_probe(b, compiler, linker, flag, source, family, profile):
    opts = pf.flags(profile, family)
    # Reproduce only the Linux export attribute of CMake's GenerateExportHeader.
    (b / "execution-registry-export.hpp").write_text(
        '#define FLOW_EXECUTION_PROFILE_REGISTRY_EXPORT __attribute__((visibility("default")))\n')
    obj = b / "registry.o"
    run(compiler, "-std=c++23", *opts, "-O3", "-DNDEBUG", "-fPIC", "-fvisibility=hidden",
        "-fvisibility-inlines-hidden", "-I", b, "-c", "src/execution/profile-registry.cpp", "-o", obj)
    test = b / "lifetime"
    check = b / "lifetime.o"
    run(compiler, "-std=c++23", "-O3", *opts, "-c", source, "-o", check)
    if pf.lto_mode(profile):
        pf.check_object(obj, profile, family)
        pf.check_object(check, profile, family)
    run(compiler, "-O3", *opts, flag, check, "-ldl", "-o", test)
    # Tiny optimized TUs can have zero remaining UB checks. The two-TU preflight
    # requires positive sanitizer evidence, the registry probe tests DSO lifetime.
    if pf.sanitizer(profile) != "ubsan":
        if not pf.lto_mode(profile):
            pf.check_object(check, profile, family)
        pf.check_binary(test, profile)
    marker(test, linker)
    failures = []
    for pin in (True, False):
        so = b / ("pinned.so" if pin else "ordinary.so")
        pin_flags = ["-Wl,-z,nodelete"] if pin else []
        run(compiler, *opts, flag, "-shared", "-Wl,-soname,libflow-execution-profile-registry.so.1",
            *pin_flags, obj, "-o", so)
        marker(so, linker)
        nodelete(so, pin)
        try:
            run(test, so, expected=0 if pin else 2)
        except RuntimeError as exc:
            failures.append(exc)
    if failures:
        error = pf.Blocked if all(isinstance(exc, pf.Blocked) for exc in failures) else RuntimeError
        raise error("\n".join(map(str, failures)))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("preset", choices=PAIRS)
    parser.add_argument("--profile", choices=pf.PROFILES, default="base")
    parser.add_argument("mode", choices=["probe", "core", "execution", "full"])
    parser.add_argument("--fetch", action="store_true", help="allow Flow to fetch pinned test deps")
    parser.add_argument("--ut-include", type=Path, help="directory with boost/ut.hpp")
    parser.add_argument("-j", type=int, default=2)
    a = parser.parse_args()
    try:
        a.profile = pf.canonical(a.profile, a.preset.split("-")[0])
    except ValueError as exc:
        parser.error(str(exc))
    require(sys.platform.startswith("linux"), "Linux is required")
    require(a.j > 0, "job count must be positive")
    require(a.mode == "full" or not (a.fetch or a.ut_include), "test options require full mode")
    root = Path("build/linker-check").resolve()
    root.mkdir(exist_ok=True, parents=True)
    b = Path(tempfile.mkdtemp(dir=root, prefix=f"{a.preset}-{a.profile}-{a.mode}-"))
    print("Build directory", b, flush=True)
    row = dict(pair=a.preset, mode=a.mode, profile=a.profile,
               lto=pf.lto_mode(a.profile), sanitizer=pf.sanitizer(a.profile),
               flags=pf.flags(a.profile, a.preset.split("-")[0]))
    def update(phase, status="running", reason=None):
        row.update(phase=phase, status=status, reason=reason)
        temp = b / "status.tmp"
        temp.write_text(json.dumps(row, indent=2) + "\n")
        temp.replace(b / "status.json")
    update("setup")
    try:
        verify_row(a, b, update)
    except (Exception, SystemExit) as exc:
        status = "blocked" if isinstance(exc, pf.Blocked) else "failed"
        update(row["phase"], status, str(exc)[-2400:])
        raise SystemExit(f"{a.preset}/{a.profile}/{a.mode}: {status} in {row['phase']}: {exc}")
    update("complete", "passed")


def verify_row(a, b, update):
    env = pf.env_for(a.profile)
    os.environ.clear()
    os.environ.update(env)
    family = a.preset.split("-")[0]
    source = Path("tests/execution-v2/profile-dso/registry-lifetime.cpp")
    require(source.is_file() and Path("CMakePresets.json").is_file(), "run from the Flow root")
    compiler, linker, flag, linker_exe = settings(a.preset)
    tools = [compiler, "readelf", linker_exe]
    if pf.sanitizer(a.profile):
        tools.append("objdump")
    if family == "clang" and pf.lto_mode(a.profile):
        tools.append("llvm-bcanalyzer")
    if a.mode != "probe":
        tools += ["cmake", "ninja"]
    if a.mode == "full":
        tools += ["ctest", "cpack"]
    for tool in tools:
        if not shutil.which(tool):
            raise pf.Blocked(f"{tool} missing from PATH")
    update("driver")
    if os.getenv("LDFLAGS"):
        raise RuntimeError("clear LDFLAGS before selecting a linker")
    versions = {tool: run(tool, "--version").splitlines()[0] for tool in tools}
    (b / "versions.json").write_text(json.dumps(versions, indent=2) + "\n")
    driver_probe(b, a.preset)
    update("profile-preflight")
    pf.preflight(b, a.preset, a.profile)
    if a.mode == "probe":
        update("registry-probe")
        direct_probe(b, compiler, linker, flag, source, family, a.profile)
        return
    full = a.mode == "full"
    execution = a.mode != "core"
    os.environ["CMAKE_BUILD_PARALLEL_LEVEL"] = str(a.j)
    opts = ["-DBUILD_TESTING=" + ("ON" if full else "OFF"),
            "-DFLOW_ENABLE_EXECUTION=" + ("ON" if execution else "OFF")]
    if execution:
        opts += ["-DFLOW_EXECUTION_PROFILE=portable"]
    if a.ut_include:
        opts += [f"-DFLOW_UT_INCLUDE={a.ut_include.resolve()}"]
    if a.fetch:
        opts += ["-DFLOW_TEST_FETCH_UT=ON", "-DFLOW_REPORTER_FETCH_JSON=ON",
                 "-DFLOW_TEST_FETCH_PUGIXML=ON"]
    update("configure")
    opts += pb.cmake_options(b, family, a.profile)
    run("cmake", *preset_args(a.preset), "-B", b, *opts)
    check_cache(b / "CMakeCache.txt", linker)
    pb.check_profile_cache(b / "CMakeCache.txt", family, a.profile)
    update("build")
    # Use a nontrivial translation unit in execution builds. A trivial fully
    # optimized pipeline may not contain any UBSan-relevant instructions.
    target = "flow-scheduling-example" if execution else "flow-hosted-example"
    only = [] if full else ["--target", target]
    if not execution and pf.lto_mode(a.profile):
        # The resource-only hosted example links flow::core (header-only).
        # Build the mixed archive explicitly to check its flow-fabric IR.
        only.append("flow-hosted")
    if execution and not full:
        only.append("flow-execution-example")
    run("cmake", "--build", b, "--parallel", a.j, "--verbose", *only)
    example = b / "examples" / target
    update("executable")
    check_executable_command(b, f"examples/{target}", flag, family, a.profile)
    pb.verify_compile(b, target, family, a.profile, full)
    pf.check_binary(example, a.profile)
    marker(example, linker)
    run(example)
    if execution:
        update("registry")
        pipeline = b / "examples/flow-execution-example"
        marker(pipeline, linker)
        run(pipeline)
        registry = b / "src/execution/libflow-execution-profile-registry.so"
        marker(registry, linker)
        nodelete(registry, True)
        if not full:
            run(compiler, "-std=c++23", *pf.flags(a.profile, family), flag, source, "-ldl", "-o", b / "lifetime")
            run(b / "lifetime", registry)
    if full:
        for name in ("portable", "portable2"):
            plugin = b / f"tests/execution-v2/libflow-profile-dso-{name}.so"
            marker(plugin, linker)
            nodelete(plugin, False)
        evidence = b / "test-evidence"
        os.environ["FLOW_TEST_EVIDENCE_DIR"] = str(evidence)
        update("ctest")
        verdicts = {}
        errors = []

        def attempt(phase, check):
            update(phase)
            try:
                check()
            except (Exception, SystemExit) as exc:
                errors.append((phase, exc))
                verdicts[phase] = {"status": "blocked" if isinstance(exc, pf.Blocked) else "failed",
                                   "reason": str(exc)}
            else:
                verdicts[phase] = {"status": "passed"}
            (b / "full.json").write_text(json.dumps(verdicts, indent=2) + "\n")

        def consumer(suite):
            items = [p for p in evidence.glob("*/suite.txt") if p.read_text().strip() == suite]
            require(items, f"missing {suite} test evidence (full mode requires glibc LP64)")
            for item in items:
                check_cache(item.parent / "configure/CMakeCache.txt", linker)
                pb.check_profile_cache(item.parent / "configure/CMakeCache.txt", family, a.profile)
                log = (item.parent / "build.log").read_text(errors="replace")
                pb.consumer_compiles(item.parent / "build/compile_commands.json", family, a.profile)
                pb.consumer_links(log, flag, family, a.profile)
                require((item.parent / "test-audit.exit").read_text().strip() == "0",
                        f"{suite}: installed tests did not pass")

        def package():
            run("cpack", "--config", b / "CPackConfig.cmake", "-B", b / "packages")
            tgz, = (b / "packages").glob("*.tar.gz")
            with tarfile.open(tgz, "r:gz") as archive:
                names = archive.getnames()
                require(any(n.endswith("/cmake/flow/flow-config.cmake") for n in names)
                        and any("/include/flow/" in n for n in names), "incomplete TGZ package")

        attempt("ctest", lambda: verify_ctest(b))
        for suite in ("core", "execution", "static"):
            attempt(suite, lambda: consumer(suite))
        attempt("package", package)
        if errors:
            phase, exc = next((e for e in errors if not isinstance(e[1], pf.Blocked)), errors[0])
            update(phase)
            raise exc


if __name__ == "__main__":
    main()
    print("PASS")
