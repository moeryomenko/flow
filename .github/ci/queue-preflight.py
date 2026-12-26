"""Run inside the same restricted container as the queue matrix."""
import json
import os
from pathlib import Path
import shutil
import subprocess as sp
import tempfile

out = Path("/exports")
ci = Path(".github/ci")
status = dict(line.split(":", 1) for line in Path("/proc/self/status").read_text().splitlines())
env = {k: int(status[k], 16 if k == "CapEff" else 10)
       for k in ("NoNewPrivs", "Seccomp", "CapEff", "TracerPid")}
env["uid"] = os.getuid()
env["readonly"] = bool(os.statvfs("/flow").f_flag & os.ST_RDONLY)
pinned = json.loads(Path("tools/format-toolchain.json").read_text())["arch_packages"]
packages = shutil.copyfile("/opt/queue-packages.txt", out / "packages.txt")
installed = dict(line.split() for line in packages.read_text().splitlines())
names = ("gcc", "clang", "llvm", "glibc", "libstdc++")
env["packages"] = {key: installed.get(key) for key in names}
(out / "environment.json").write_text(json.dumps(env, indent=2))
if (not env["uid"] or not env["readonly"] or env["NoNewPrivs"] != 1
        or env["Seccomp"] != 2 or env["CapEff"] or env["TracerPid"]):
    raise SystemExit("Unexpected container security settings or active tracer")
if any(installed.get(k) != pinned[k] for k in names):
    raise SystemExit("Unexpected toolchain versions")
for tool in ("cmake", "ctest", "ninja", "nm", "sha256sum", "bash", "grep", "tee"):
    if not shutil.which(tool):
        raise SystemExit(f"Missing tool: {tool}")


def probe(cxx, san, folder, log):
    thread = san == "thread"
    source = "tests/consumer/queue.cpp" if thread else ci / "queue-leak.cpp"
    options = dict(os.environ, ASAN_OPTIONS="halt_on_error=1:detect_leaks=1",
                   LSAN_OPTIONS="exitcode=23:detect_leaks=1", TSAN_OPTIONS="halt_on_error=1:exitcode=66")
    with tempfile.TemporaryDirectory() as tmp:
        exe = Path(tmp) / "control"
        sp.run([cxx, "-std=c++23", "-O0", "-g1", "-Iinclude", f"-fsanitize={san}",
                source, "-o", exe], stdout=log, stderr=sp.STDOUT, check=True, timeout=120)
        cmd = [exe] if thread else ["python3", ci / "queue-leak.py", exe, folder]
        return sp.run(cmd, stdout=log, stderr=sp.STDOUT, env=options, timeout=60).returncode


results = {}
for compiler, cxx in (("gcc", "g++"), ("clang", "clang++")):
    for profile, sanitizer in (("asan", "address"), ("lsan", "leak"), ("tsan", "thread")):
        name = f"{compiler}-{profile}"
        folder = out / name
        folder.mkdir()
        with (folder / "probe.log").open("w") as log:
            try:
                results[name] = probe(cxx, sanitizer, folder, log)
            except (OSError, sp.SubprocessError) as error:
                print(error, file=log)
                results[name] = "error"
        (out / "probes.json").write_text(json.dumps(results, indent=2))
raise SystemExit(int(any(results.values())))
