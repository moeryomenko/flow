#!/usr/bin/env python3
"""Compare GNU ld.bfd, mold and Wild on Linux. No dependency downloads."""
import argparse
import concurrent.futures
import csv
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import shlex
import shutil
import subprocess as sp
import sys
import time

import profiles as pf
import profile_build as pb
from linkstats import schedule, summarize, write_summary
from verify import (PAIRS, check_cache, check_executable_command, check_selector,
                    driver_probe, marker, nodelete, preset_args, require, settings)

TARGET = "examples/flow-scheduling-example"
EXAMPLES = [TARGET, "examples/flow-execution-example", "examples/flow-hosted-example",
            "examples/flow-pipe-example"]
FIELDS = ["label", "profile", "case", "pair", "round", "position", "wall_ms", "cpu_ms", "rss_kib",
          "bytes", "user_ms", "system_ms", "log"]


def dump(path, value):
    path.write_text(json.dumps(value, indent=2, ensure_ascii=False) + "\n")


def output(*argv):
    return sp.check_output(argv, text=True, stderr=sp.STDOUT).strip()


def optional(path):
    try:
        return Path(path).read_text().strip()
    except OSError:
        return None


def host():
    cpuinfo = Path("/proc/cpuinfo").read_text()
    affinity = sorted(os.sched_getaffinity(0))
    policy = Path("/sys/devices/system/cpu") / f"cpu{affinity[0]}" / "cpufreq"
    def field(name):
        match = re.search(rf"^{name}\s*:\s*(.+)$", cpuinfo, re.M)
        return match[1] if match else "unavailable"
    group = Path("/sys/fs/cgroup")
    for line in Path("/proc/self/cgroup").read_text().splitlines():
        if line.startswith("0::/"):
            group /= line[4:]
    return dict(os=platform.freedesktop_os_release().get("PRETTY_NAME"), cgroup=str(group),
                cpu=field("model name"), microcode=field("microcode"),
                hypervisor="hypervisor" in field("flags").split(), kernel=platform.release(),
                machine=platform.machine(), affinity=affinity, python=platform.python_version(),
                governor=optional(policy / "scaling_governor"),
                driver=optional(policy / "scaling_driver"),
                smt=optional("/sys/devices/system/cpu/smt/active"),
                cpu_limit=optional(group / "cpu.max"),
                memory_limit=optional(group / "memory.max"),
                ram=Path("/proc/meminfo").read_text().splitlines()[0],
                load_start=os.getloadavg())


def check_host(info, smoke):
    if not smoke:
        require(re.search(r"\bAMD Ryzen 7 7800X3D\b", info["cpu"]) and
                info["machine"] == "x86_64" and not info["hypervisor"],
                f"Expected a native Ryzen 7 7800X3D, found {info['cpu']}. Use --smoke for diagnostics.")


def timed(argv, log):
    """Wall time from spawning until wait4, CPU and peak RSS from this child only."""
    argv = [str(x) for x in argv]
    with log.open("wb") as fd:
        fd.write(("$ " + shlex.join(argv) + "\n").encode())
        fd.flush()
        start = time.perf_counter_ns()
        with sp.Popen(argv, stdout=fd, stderr=sp.STDOUT) as proc:
            _, status, usage = os.wait4(proc.pid, 0)
            end = time.perf_counter_ns()
            proc.returncode = os.waitstatus_to_exitcode(status)
        require(proc.returncode == 0, f"exit {proc.returncode}, see {log}")
    return dict(wall_ms=(end-start)/1e6, cpu_ms=(usage.ru_utime+usage.ru_stime)*1000,
                rss_kib=usage.ru_maxrss, user_ms=usage.ru_utime*1000,
                system_ms=usage.ru_stime*1000)


def logged(argv, log):
    with log.open("w") as fd:
        fd.write("$ " + shlex.join([str(x) for x in argv]) + "\n")
        fd.flush()
        rc = sp.run(argv, stdout=fd, stderr=sp.STDOUT).returncode
    require(rc == 0, f"exit {rc}, see {log}")


def sha(path):
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def driver_flags(profile, family):
    opts = pf.flags(profile, family)
    return opts if pf.lto_mode(profile) else ["-fno-lto", *opts]


def build_objects(root, cc, units, width, jobs, profile="base"):
    # Each linker gets exactly the same files, in the same order, within a compiler family.
    compiler = settings(cc+"-bfd")[0]
    root.mkdir(parents=True)
    symbols = [f"part_{i}" for i in range(units)]
    for i, name in enumerate(symbols):
        names = [f"leaf<{i * width + k}>" for k in range(width)]
        (root / f"{name}.cpp").write_text(
            "using U = unsigned long long;\n"
            "template<unsigned I> [[gnu::noinline]] U leaf(U n) { return n + I; }\n"
            "static U (*volatile table[])(U) = {" + ",".join(names) + "};\n"
            f'extern "C" U {name}(U n) {{\n'
            "  U sum = 0;\n  for (auto fn : table) sum += fn(n);\n  return sum;\n}\n")
    n = units * width
    (root / "main.cpp").write_text(
        "using U = unsigned long long;\n" +
        "".join(f'extern "C" U {s}(U);\n' for s in symbols) +
        "int main(int argc, char**) {\n"
        "  volatile int n = argc;\n  if (n + 41 != 42) return 1;\n"
        "  U sum = 0;\n" +
        "".join(f"  sum += {s}(17);\n" for s in symbols) +
        f"  return sum == {17*n + n*(n-1)//2}ULL ? 0 : 1;\n}}\n")
    def compile_one(name):
        src = root / (name + ".cpp")
        obj = src.with_suffix(".o")
        logged([compiler, "-std=c++23", "-O2", "-g", *driver_flags(profile, cc), "-ffunction-sections",
                "-fdata-sections", "-c", src, "-o", obj], src.with_suffix(".log"))
        return obj
    with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as pool:
        objects = list(pool.map(compile_one, ["main"]+symbols))
    pf.check_object(objects[0], profile, cc)
    if pf.lto_mode(profile):
        for obj in objects[1:]:
            pf.check_object(obj, profile, cc)
    hashes = {p.name: sha(p) for p in objects}
    dump(root / "objects.json", hashes)
    return objects, hashes


def check_relink(text, flag):
    lines = [line for line in text.splitlines() if re.match(r"^\[\d+/\d+\] ", line)]
    require(len(lines) == 1 and lines[0].startswith("[1/1] "), "expected exactly one Ninja edge")
    args = shlex.split(lines[0])
    require("-c" not in args and "--regenerate-during-build" not in args and
            any(x == "-o" and args[i+1] == TARGET for i, x in enumerate(args[:-1])),
            "expected only the final scheduling example link")
    check_selector(lines[0], flag)
    return lines[0]


def validate_elf(exe, linker, profile=None):
    require(exe.is_file(), f"missing output: {exe}")
    marker(exe, linker)
    if profile:
        pf.check_binary(exe, profile)
    proc = sp.run([exe], stdout=sp.PIPE, stderr=sp.STDOUT, text=True, errors="replace", timeout=30)
    if proc.returncode:
        error = pf.Blocked if pf.is_blocked(proc.stdout) else RuntimeError
        raise error(f"{exe} validation failed ({proc.returncode}): {proc.stdout[-2000:]}")
    return exe.stat().st_size


class Bench:
    def __init__(self, a, label):
        self.label = label
        self.a = a
        self.profile = a.profile
        self.out = a.out
        self.trees = {}
        self.objects = {}
        self.rows = []
        self.expected = {}
        self.plan = {}
        self.standard_library = None

    def clean(self, pair, tag, log):
        _, linker, flag, _ = settings(pair)
        b = self.out / "builds" / pair / tag
        require(not b.exists(), f"existing build directory {b}")
        family = pair.split("-")[0]
        opts = pb.cmake_options(b, family, self.profile)
        logged(["cmake", *preset_args(pair), "-B", b, "-DBUILD_TESTING=OFF",
                "-DFLOW_ENABLE_EXECUTION=ON", "-DFLOW_EXECUTION_PROFILE=portable",
                "-DFLOW_BUILD_BENCHMARKS=OFF", *opts,
                "-DCMAKE_CXX_COMPILER_LAUNCHER:STRING=", "-DCMAKE_CXX_LINKER_LAUNCHER:STRING="],
               log.with_suffix(".configure.log"))
        check_cache(b / "CMakeCache.txt", linker)
        pb.check_profile_cache(b / "CMakeCache.txt", family, self.profile)
        require(re.search(r"^CMAKE_BUILD_TYPE:[^=]+=Release$", (b / "CMakeCache.txt").read_text(), re.M),
                "expected Release")
        library = json.loads((b / "package/toolchain.json").read_text())["standard_library"]
        require(library and self.standard_library in (None, library), "standard library changed")
        self.standard_library = library
        sample = timed(["ninja", "-C", b, "-j", self.a.jobs, "-v", *EXAMPLES], log)
        check_executable_command(b, TARGET, flag, family, self.profile)
        pb.verify_compile(b, Path(TARGET).name, family, self.profile)
        pf.check_binary(b / TARGET, self.profile)
        sample["bytes"] = sum(validate_elf(b / name, linker) for name in EXAMPLES)
        registry = b / "src/execution/libflow-execution-profile-registry.so"
        marker(registry, linker)
        nodelete(registry, True)
        self.trees[pair] = b
        return sample

    def relink(self, pair, tag, log):
        _, linker, flag, _ = settings(pair)
        b = self.trees[pair]
        exe = b / TARGET
        require(exe.is_file() and not exe.is_symlink() and exe.resolve().is_relative_to(self.out),
                "refusing to remove a non-local result")
        exe.unlink()
        dry = output("ninja", "-C", b, "-n", "-j1", "-v", TARGET)
        log.with_suffix(".plan").write_text(dry + "\n")
        plan = check_relink(dry, flag)
        pb.check_options(shlex.split(plan), pair.split("-")[0], self.profile)
        recipe = (b / "link-command.txt").read_text().strip()
        require(shlex.split(plan)[1:] == shlex.split(recipe), "relink inputs or options changed")
        self.check_inputs(pair)
        sample = timed(["ninja", "-C", b, "-j1", "-v", TARGET], log)
        actual = check_relink(log.read_text(), flag)
        require(actual == plan, "Ninja executed a different recipe")
        self.check_inputs(pair)
        sample["bytes"] = validate_elf(exe, linker, self.profile)
        return sample

    def stress(self, pair, tag, log):
        compiler, linker, flag, _ = settings(pair)
        objects, hashes = self.objects[pair.split("-")[0]]
        require([(p.name, sha(p)) for p in objects] == list(hashes.items()), "stress inputs changed")
        exe = self.out / "drivers" / pair / "stress"
        exe.unlink(missing_ok=True)
        opts = driver_flags(self.profile, pair.split("-")[0])
        cmd = [compiler, flag, "-O2", "-g", *opts, "-Wl,--gc-sections", *objects, "-o", exe]
        sample = timed(cmd, log)
        sample["bytes"] = validate_elf(exe, linker, self.profile)
        return sample

    def check_inputs(self, pair):
        for name, digest in self.inputs[pair]:
            require(sha(self.trees[pair] / name) == digest, f"changed relink input {name}")

    def flow_hashes(self):
        grouped = {}
        per_pair = {}
        for pair, b in self.trees.items():
            family = pair.split("-")[0]
            args = shlex.split((b / "link-command.txt").read_text())
            files = [x for x in args if x.endswith((".o", ".a"))]
            require(any(x.endswith(".o") for x in files) and any(x.endswith(".a") for x in files),
                    f"could not audit Flow inputs for {pair}")
            values = [(x, sha(b / x)) for x in files]
            dump(b / "link-inputs.json", values)
            # Slim GCC objects can contain a per-TU random suffix. Do not equate
            # independent IPO builds byte for byte. Enforce stable inputs within
            # every tree and identical names/order for the three link recipes.
            per_pair[pair] = values
            comparable = files if pf.lto_mode(self.profile) else values
            require(grouped.setdefault(family, comparable) == comparable,
                    f"Flow .o or .a inputs differ for {family}, compare link-inputs.json")
        return per_pair

    def collect(self, name, count, warmups, fn):
        self.expected[name] = count
        index = 100 * len(self.expected)
        plan = schedule(self.a.pairs, warmups, self.a.seed+index) if warmups else []
        plan += schedule(self.a.pairs, count, self.a.seed+index+1)
        self.plan[name] = dict(warmups=warmups, order=plan)
        dump(self.out / "plan.json", self.plan)
        for i, order in enumerate(plan):
            round_no = i - warmups
            tag = f"warmup{i:03d}" if round_no < 0 else f"run{round_no:03d}"
            for pos, pair in enumerate(order):
                print(name, tag, pair, flush=True)
                log = self.out / "logs" / f"{name}-{tag}-{pair}.log"
                sample = fn(pair, tag, log)
                sample.update(label=self.label, profile=self.profile, case=name, pair=pair, round=round_no, position=pos,
                              log=str(log.relative_to(self.out)))
                dest = self.out / ("warmups.csv" if round_no < 0 else "raw.csv")
                new = not dest.exists()
                with dest.open("a", newline="") as fd:
                    wr = csv.DictWriter(fd, fieldnames=FIELDS)
                    if new:
                        wr.writeheader()
                    wr.writerow(sample)
                if round_no >= 0:
                    self.rows.append(sample)

    def run(self):
        a = self.a
        if a.suite in ("all", "flow"):
            self.collect("flow-clean", a.clean_runs, 1, self.clean)
            self.inputs = self.flow_hashes()
            self.collect("flow-relink", a.runs, a.warmups, self.relink)
            require(self.inputs == self.flow_hashes(), "Flow link inputs changed during timing")
        if a.suite in ("all", "stress"):
            for cc in sorted({p.split("-")[0] for p in a.pairs}):
                self.objects[cc] = build_objects(self.out / "objects" / cc,
                                                  cc, a.units, a.width, a.jobs, self.profile)
            self.collect("stress-driver", a.runs, a.warmups, self.stress)
            for objects, hashes in self.objects.values():
                require({p.name: sha(p) for p in objects} == hashes, "object contents changed")
        return [dict(profile=a.profile, **row)
                for row in summarize(self.rows, a.pairs, self.expected, a.seed)]


def source_meta():
    git = sp.run(["git", "rev-parse", "HEAD"], capture_output=True, text=True)
    if git.returncode:
        return {"sha": None}
    return dict(sha=git.stdout.strip(),
                tracked_dirty=bool(output("git", "status", "--porcelain", "--untracked-files=no")),
                diff_sha256=hashlib.sha256(sp.check_output(["git", "diff", "--binary", "HEAD"])).hexdigest())


def parse(argv=None):
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--out", type=Path, required=True, help="a NEW result directory")
    p.add_argument("--smoke", action="store_true", help="diagnostics on any CPU, not reference data")
    p.add_argument("--plan-only", action="store_true", help="write the intended cells and counts without timing")
    p.add_argument("--profile", choices=(*pf.PROFILES, "all"), default="base",
                   help="all runs the full matrix. lto alone also selects Clang ThinLTO for compatibility")
    p.add_argument("--suite", choices=["all", "flow", "stress"], default="all")
    p.add_argument("--pairs", nargs="+", choices=PAIRS, help="narrow the matrix for smoke tests")
    p.add_argument("--runs", type=int, help="relink and stress samples per pair (30)")
    p.add_argument("--clean-runs", type=int, help="fresh builds per pair (6)")
    p.add_argument("--warmups", type=int, help="relink and stress warmups (2)")
    p.add_argument("--units", type=int, help="generated translation units (96)")
    p.add_argument("--width", type=int, help="leaf functions per translation unit (256)")
    p.add_argument("--seed", type=int, default=78003)
    p.add_argument("-j", "--jobs", type=int, default=4, help="build jobs, relink uses one edge")
    a = p.parse_args(argv)
    for k, small, regular in (("runs", 2, 30), ("clean_runs", 1, 6), ("warmups", 1, 2),
                              ("units", 3, 96), ("width", 8, 256)):
        if getattr(a, k) is None:
            setattr(a, k, small if a.smoke else regular)
    require(min(a.jobs, a.units, a.width, a.runs, a.clean_runs, a.warmups) > 0, "positive counts required")
    eligible = [pair for pair in PAIRS if a.profile in ("all", "lto") or
                a.profile in pf.profiles_for(pair.split("-")[0])]
    a.pairs = a.pairs or eligible
    require(len(set(a.pairs)) == len(a.pairs), "duplicate pairs")
    require(set(a.pairs) <= set(eligible), f"unsupported compiler for {a.profile}")
    require(a.smoke or set(a.pairs) == set(eligible), "subset requires --smoke")
    a.out = a.out.resolve()
    return a


def groups(a):
    # Avoid a synthetic GCC row for either Clang mode, even in a --smoke subset.
    for family in ("gcc", "clang"):
        pairs = [p for p in a.pairs if p.split("-")[0] == family]
        if not pairs:
            continue
        profiles = pf.profiles_for(family) if a.profile == "all" else (pf.canonical(a.profile, family),)
        for profile in profiles:
            yield family, profile, pairs


def design(a):
    cases = {}
    if a.suite != "stress":
        cases["flow-clean"] = (1, a.clean_runs)
        cases["flow-relink"] = (a.warmups, a.runs)
    if a.suite != "flow":
        cases["stress-driver"] = (a.warmups, a.runs)
    cells = [dict(pair=pair, profile=p, lto=pf.lto_mode(p), sanitizer=pf.sanitizer(p),
                  flags=pf.flags(p, family), selector=settings(pair)[2])
             for family, p, pairs in groups(a) for pair in pairs]
    require(cells and len({(c["pair"], c["profile"]) for c in cells}) == len(cells),
            "empty or duplicate design")
    return dict(status="plan-only", smoke=a.smoke, jobs=a.jobs, suite=a.suite, seed=a.seed,
                units=a.units, width=a.width,
                counts={name: dict(warmups=w, measured=n) for name, (w, n) in cases.items()},
                measured=len(cells) * sum(n for _, n in cases.values()),
                warmups=len(cells) * sum(w for w, _ in cases.values()),
                fresh_trees=len(cells) * sum(cases.get("flow-clean", (0, 0))), cells=cells)


def preflight_pairs(a, pair_status):
    valid = []
    for pair in a.pairs:
        driver = a.out / "drivers" / pair
        driver.mkdir(parents=True)
        try:
            ld = settings(pair)[3]
            if not shutil.which(ld):
                raise pf.Blocked(f"missing {ld}")
            driver_probe(driver, pair)
            pf.preflight(driver, pair, a.profile)
        except (Exception, SystemExit) as exc:
            value = "blocked" if isinstance(exc, pf.Blocked) else "failed"
            pair_status[pair] = dict(status=value, stage="preflight", reason=str(exc)[-2000:])
            print(pair, a.profile, value, exc, file=sys.stderr)
        else:
            pair_status[pair] = dict(status="ready")
            valid.append(pair)
    dump(a.out / "preflight.json", pair_status)
    return valid


def run_profile(a, state):
    env = pf.env_for(a.profile)
    os.environ.clear()
    os.environ.update(env)
    info = host()
    check_host(info, a.smoke)
    family = a.pairs[0].split("-")[0]
    flow = a.suite != "stress"
    if flow:
        require(Path("src/execution/profile-registry.cpp").is_file() and
                Path("CMakePresets.json").is_file(), "run from the Flow checkout root")
    require(not a.out.exists(), f"refusing to overwrite {a.out}")
    os.environ.update(LC_ALL="C", NINJA_STATUS="[%f/%t] ", CCACHE_DISABLE="1")
    conflicts = [k for k in ("CXXFLAGS", "CPPFLAGS", "CFLAGS", "LDFLAGS", "LD_PRELOAD",
                              "CMAKE_TOOLCHAIN_FILE", "CMAKE_CXX_COMPILER_LAUNCHER",
                              "CMAKE_CXX_LINKER_LAUNCHER", "MAKEFLAGS", "MOLD_JOBS",
                              "WILD_THREADS", "RAYON_NUM_THREADS") if os.getenv(k)]
    require(not conflicts, f"clear overrides before comparing: {conflicts}")
    compiler = settings(a.pairs[0])[0]
    required = {"readelf", "git", compiler}
    if flow:
        required.update(["cmake", "ninja"])
    if pf.sanitizer(a.profile):
        required.add("objdump")
    if family == "clang" and pf.lto_mode(a.profile):
        required.add("llvm-bcanalyzer")
    tools = required | {"objdump"} | {settings(p)[3] for p in a.pairs}
    if family == "clang":
        tools.add("llvm-bcanalyzer")
    if flow:
        prefix = "gcc-" if family == "gcc" else "llvm-"
        tools.update((prefix + "ar", prefix + "ranlib"))
    missing = sorted(t for t in required if not shutil.which(t))
    if missing:
        raise pf.Blocked(f"missing tools: {missing}")
    label = ("SMOKE, diagnostic only" if a.smoke else "Native hardware") + " / " + info["cpu"] + " / " + family + " / " + a.profile
    print(label, flush=True)
    a.out.mkdir(parents=True)
    (a.out / "logs").mkdir()
    meta = dict(label=label, status="incomplete", host=info, profile=a.profile,
                family=family, lto=pf.lto_mode(a.profile), sanitizer=pf.sanitizer(a.profile),
                flags=pf.flags(a.profile, family),
                runtime={k: v for k, v in os.environ.items()
                         if k in ("ASAN_OPTIONS", "UBSAN_OPTIONS", "TSAN_OPTIONS")},
                args={**vars(a), "out": str(a.out)}, source=source_meta(),
                started_utc=time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
                scripts={p.name: sha(p) for p in Path(__file__).parent.glob("*.py")},
                presets={p: sha(Path(p)) for p in ("CMakePresets.json", "CMakeUserPresets.json")
                         if Path(p).is_file()})
    dump(a.out / "manifest.json", meta)
    versions = {t: {"path": shutil.which(t), "version": output(t, "--version")} if shutil.which(t)
                else None for t in sorted(tools)}
    dump(a.out / "versions.json", versions)
    valid = preflight_pairs(a, state["pairs"])
    if not valid:
        if all(r["status"] == "blocked" for r in state["pairs"].values()):
            raise pf.Blocked("all preflights blocked")
        raise RuntimeError("no valid preflight")
    meta["measured_pairs"] = valid
    timed_args = argparse.Namespace(**{**vars(a), "pairs": valid})
    bench = Bench(timed_args, label)
    summary = bench.run()
    meta["standard_library"] = bench.standard_library
    require(source_meta() == meta["source"], "tracked sources changed during the benchmark")
    require(all(sha(Path(p)) == digest for p, digest in meta["presets"].items()),
            "presets changed during the benchmark")
    require(all(sha(Path(__file__).parent / p) == digest for p, digest in meta["scripts"].items()),
            "benchmark scripts changed during the benchmark")
    require(sorted(os.sched_getaffinity(0)) == info["affinity"], "affinity changed")
    write_summary(a.out, summary, label)
    meta.update(status="complete" if valid == a.pairs else "partial", load_end=os.getloadavg(),
                finished_utc=time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()))
    dump(a.out / "manifest.json", meta)
    for pair in valid:
        state["pairs"][pair] = dict(status="complete")
    state["status"] = meta["status"]
    print("Completed", a.out / "report.md")


def contrasts(rows):
    by_key = {(r["pair"], r["case"], r["profile"]): r for r in rows}
    require(len(by_key) == len(rows), "duplicate comparison cell")
    for row in rows:
        mode = pf.lto_mode(row["profile"])
        san = pf.sanitizer(row["profile"])
        row.update(lto=mode, sanitizer=san)
        def ratio(profile):
            ref = by_key.get((row["pair"], row["case"], profile))
            if ref is None or ref["n"] != row["n"]:
                return None
            return row["wall_p50_ms"] / ref["wall_p50_ms"]
        row["profile_over_base"] = ratio("base")
        row["lto_over_native"] = ratio(san or "base") if mode else None
        row["san_over_plain"] = ratio(mode or "base") if san else None
        row["full_over_thin"] = (ratio("thin-lto" + ("-" + san if san else ""))
                                  if mode == "full-lto" else None)


def aggregate(out, states, label):
    accepted, references = [], {}
    for key, state in states.items():
        if state["status"] not in ("complete", "partial"):
            continue
        family, profile = key.split("/")
        path = out / key
        meta = json.loads((path / "manifest.json").read_text())
        require(meta["status"] == state["status"] and meta["profile"] == profile
                and meta["family"] == family and profile in pf.profiles_for(family),
                f"inconsistent status for {key}")
        fingerprint = [meta.get("standard_library"), meta["source"], meta["scripts"], meta["presets"],
                       json.loads((path / "versions.json").read_text()),
                       {k: v for k, v in meta["args"].items() if k not in ("profile", "out")},
                       {k: v for k, v in meta["host"].items() if k != "load_start"}]
        require(references.setdefault(family, fingerprint) == fingerprint,
                f"environment changed across profiles at {key}")
        valid = {pair for pair, rec in state["pairs"].items() if rec["status"] == "complete"}
        require(valid and valid == set(meta["measured_pairs"])
                and all(p.startswith(family + "-") for p in valid), f"pair mismatch for {key}")
        rows = json.loads((path / "summary.json").read_text())
        args = meta["args"]
        cases = {}
        if args["suite"] != "stress":
            cases.update({"flow-clean": args["clean_runs"], "flow-relink": args["runs"]})
        if args["suite"] != "flow":
            cases["stress-driver"] = args["runs"]
        expected = {(pair, case, n) for pair in valid for case, n in cases.items()}
        require(len(rows) == len(expected) and all(r["profile"] == profile for r in rows)
                and {(r["pair"], r["case"], r["n"]) for r in rows} == expected,
                f"unexpected or incomplete summary for {key}")
        accepted.extend(rows)
    contrasts(accepted)
    lines = [f"# Flow profiles — {label}", "", "| Group | Status | Pair results |", "|---|---|---|"]
    for key, item in states.items():
        cells = ", ".join(f"{p} {s['status']}" for p, s in item["pairs"].items())
        lines.append(f"| {key} | {item['status']} | {cells} |")
    lines += ["", "| Profile | Case | Pair | n | p50 ms | p95 ms | CPU ms | Peak KiB | BFD / pair | Profile / base | LTO / native | San / plain | Full / thin |",
              "|---|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|"]
    for row in accepted:
        def fmt(x):
            return "—" if x is None else f"{x:.3f}×"
        lines.append(("| {profile} | {case} | {pair} | {n} | {wall_p50_ms:.3f} | {wall_p95_ms:.3f} | "
                      "{cpu_p50_ms:.3f} | {rss_max_kib} | {speed} | {cost} | {ipo} | {san} | {full} |").format(
                          **row, speed=fmt(row["speedup_vs_bfd"]), cost=fmt(row["profile_over_base"]),
                          ipo=fmt(row["lto_over_native"]), san=fmt(row["san_over_plain"]),
                          full=fmt(row["full_over_thin"])))
    lines += ["", "BFD / pair is a matched speedup within each compiler and profile. Other ratios "
              "divide independent wall medians for the same pair and workload. LTO / native holds "
              "the sanitizer fixed, San / plain holds LTO fixed and Full / thin compares Clang "
              "modes at the same sanitizer setting. Above 1 in these cost columns means more time.",
              "", "Sequential groups can drift. See group reports for MAD and matched intervals. "
              "Empty cells have no applicable or complete reference. Program execution is untimed.", ""]
    dump(out / "comparison.json", accepted)
    if accepted:
        with (out / "comparison.csv").open("w", newline="") as fp:
            wr = csv.DictWriter(fp, fieldnames=list(accepted[0]))
            wr.writeheader()
            wr.writerows(accepted)
    (out / "report.md").write_text("\n".join(lines))


def main():
    a = parse()
    require(not a.out.exists(), f"refusing to overwrite {a.out}")
    plan = design(a)
    if a.plan_only:
        a.out.mkdir(parents=True)
        dump(a.out / "design.json", plan)
        print("Plan only", len(plan["cells"]), "cells,", plan["measured"], "samples,", plan["warmups"], "warmups")
        return
    require(sys.platform.startswith("linux"), "Linux required")
    info = host()
    check_host(info, a.smoke)
    a.out.mkdir(parents=True)
    dump(a.out / "design.json", plan)
    label = ("SMOKE, diagnostic only" if a.smoke else "Native hardware") + " / " + info["cpu"]
    statuses = {f"{family}/{p}": dict(status="pending", pairs={x: dict(status="pending") for x in pairs})
                for family, p, pairs in groups(a)}
    matrix = dict(label=label, status="incomplete", profiles=statuses)
    for family, profile, pairs in groups(a):
        key = f"{family}/{profile}"
        sub = argparse.Namespace(**vars(a))
        sub.out, sub.profile, sub.pairs = a.out / key, profile, pairs
        state = statuses[key]
        state["status"] = "running"
        dump(a.out / "matrix.json", matrix)
        saved = dict(os.environ)
        try:
            run_profile(sub, state)
        except (Exception, SystemExit) as exc:
            status = "blocked" if isinstance(exc, pf.Blocked) else "failed"
            state.update(status=status, reason=str(exc)[-2000:])
            for item in state["pairs"].values():
                if item["status"] in ("pending", "ready"):
                    item["status"] = "incomplete" if item["status"] == "ready" else status
            print(key, status, exc, file=sys.stderr)
        finally:
            os.environ.clear()
            os.environ.update(saved)
            dump(a.out / "matrix.json", matrix)
    aggregate(a.out, statuses, label)
    require(all(s["status"] == "complete" and all(c["status"] == "complete" for c in s["pairs"].values())
                for s in statuses.values()), f"incomplete profile matrix, see {a.out}/matrix.json")
    matrix["status"] = "complete"
    dump(a.out / "matrix.json", matrix)
    print("Completed", a.out / "report.md")


if __name__ == "__main__":
    main()
