"""Run the queue workflow locally or a single matrix cell on GitHub Actions."""
import argparse
import hashlib
import itertools
import json
import os
from pathlib import Path
import platform
import re
import runpy
import shlex
import shutil
import signal
import subprocess as sp
import sys
import tempfile
import time
import uuid

CI = Path(__file__).resolve().parent
ROOT = CI.parent.parent
RECIPE = CI / "queue.Containerfile"
BOOTSTRAP = CI / "arch-packages.sh"
LABEL = "org.flow.queue.recipe"
SAN = {"release": "none", "asan": "address", "lsan": "leak",
       "ubsan": "undefined", "tsan": "thread"}


def require(ok, message):
    if not ok:
        raise ValueError(message)


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def recipe_digest():
    return hashlib.sha256((sha(RECIPE) + sha(BOOTSTRAP)).encode()).hexdigest()


def matrix():
    # Keep these two literal arrays JSON-compatible. No host PyYAML dependency.
    yml = (CI.parent / "workflows/queue-protocol.yml").read_text()
    axes = {}
    for key, values in (("compiler", ["gcc", "clang"]), ("profile", list(SAN))):
        rows = re.findall(rf"^        {key}: (\[.*\])$", yml, re.M)
        require(len(rows) == 1 and json.loads(rows[0]) == values, f"Unexpected workflow {key}")
        axes[key] = json.loads(rows[0])
    return ["-".join(pair) for pair in itertools.product(*axes.values())]


def image(engine, out, reuse):
    def get(*args):
        return sp.check_output([engine, *args], text=True, timeout=60).strip()

    version = get("version")
    (out / "engine.txt").write_text(version + "\n")
    spec = recipe_digest()
    if not reuse:
        tag = "localhost/flow-queue-toolchain:" + spec
        with tempfile.TemporaryDirectory() as ctx, (out / "image.log").open("w") as log:
            shutil.copyfile(RECIPE, Path(ctx) / "Dockerfile")
            shutil.copyfile(BOOTSTRAP, Path(ctx) / BOOTSTRAP.name)
            cmd = [engine, "build", "--platform=linux/amd64", "--label", f"{LABEL}={spec}",
                   "--tag", tag, ctx]
            print("Building toolchain. See", log.name, flush=True)
            sp.run(cmd, check=True, stdout=log, stderr=sp.STDOUT, timeout=1050)
    else:
        require(re.fullmatch(r"(sha256:)?[0-9a-f]{64}", reuse), "Expected full local image ID")
    meta = json.loads(get("image", "inspect", reuse or tag))[0]
    actual = meta["Id"].removeprefix("sha256:")
    require(re.fullmatch("[0-9a-f]{64}", actual), "Malformed local image ID")
    if reuse:
        require(actual == reuse.removeprefix("sha256:"), "Image ID mismatch")
    require(meta["Os"] == "linux" and meta["Architecture"] == "amd64", "Need linux/amd64")
    labels = meta["Config"].get("Labels") or meta.get("Labels") or {}
    require(labels.get(LABEL) == spec, "Toolchain recipe does not match image")
    (out / "image.id").write_text(actual + "\n")
    (out / "image.json").write_text(json.dumps({"image": actual, "recipe_sha256": spec,
                                                "base": RECIPE.read_text().splitlines()[0]}, indent=2))
    user = ["--user", f"{os.getuid()}:{os.getgid()}"]
    if engine == "podman":
        if os.getuid() != 0:
            user.append("--userns=keep-id")
    elif "rootless" in get("info", "--format", "{{json .SecurityOptions}}"):
        user = ["--user", "0:0"]  # UID 0 maps to the unprivileged daemon owner.
    return actual, user


def validate(folder, job, revision):
    compiler, profile = job.split("-")
    r = folder / "reports"
    for name in ("packages.txt", "run.log", "static-summary.md", "installed.sha256"):
        require((r / name).stat().st_size, f"Empty {name}")
    packages = dict(line.split(maxsplit=1) for line in (r / "packages.txt").read_text().splitlines())
    pinned = json.loads((ROOT / "tools/format-toolchain.json").read_text())["arch_packages"]
    for key in ("gcc", "clang", "llvm", "glibc", "libstdc++"):
        require(packages.get(key) == pinned[key], f"Toolchain version drift: {key}")
    env = (r / "environment.txt").read_text().splitlines()
    for item in (f"compiler={compiler}", f"profile={profile}", f"revision={revision}",
                 "rounds=11", "seed=137"):
        require(item in env, f"Missing {item}")
    digest = sha(ROOT / "include/flow/ext/queue.hpp")
    installed = (r / "installed.sha256").read_text().splitlines()
    require(len(installed) == 2 and installed[0].endswith("/moved/lib/cmake/flow/flow-config.cmake")
            and installed[1].startswith(digest + "  ")
            and installed[1].endswith("/moved/include/flow/ext/queue.hpp"), "Bad installed prefix")
    report = runpy.run_path(str(CI / "queue-report.py"))
    for name in ["source", "installed"] + (["smoke"] if profile == "release" else []):
        report["suite"](r / f"{name}.xml", name)
    static = json.loads((r / "static-checks.json").read_text())
    for tree in ("build", "consumer"):
        test = static[tree]["flow-static-queue"]
        guard = static[tree]["flow-static-queue-noalloc"]
        require(test["sanitizer"] == SAN[profile] and guard["sanitizer"] == "none"
                and guard["probe_new"] == "SIGABRT", "Static configuration mismatch")
        if profile == "tsan":
            repeat = (r / f"repeat-{tree}.log").read_text()
            require(repeat.count("Passed") == 10 and "100% tests passed" in repeat,
                    "Incomplete TSan repeats")
            for src in ("static-queue.cpp", "static-threaded.cpp"):
                require(test["objects"][src]["tsan"], f"Missing TSan for {src}")
    if profile in ("asan", "lsan"):
        status, log = (r / "leak-probe.log").read_text().split("\n", 1)
        require(status == "exit=23", "Unexpected LSan exit")
        runpy.run_path(str(CI / "queue-leak.py"))["check"](23, log)
    if profile == "release":
        with tempfile.TemporaryDirectory() as tmp:
            check = Path(tmp)
            samples = check / "run-export"
            samples.mkdir()
            for f in ("raw.csv", "summary.csv"):
                shutil.copyfile(folder / "benchmark" / f, samples / f)
            report["benchmark"](check, 11, check / "verified")
            require((folder / "benchmark/summary.md").read_bytes() ==
                    (check / "verified/summary.md").read_bytes(), "Benchmark table mismatch")
            require((folder / "benchmark/environment.txt").read_bytes() ==
                    (r / "environment.txt").read_bytes(), "Benchmark metadata mismatch")
    else:
        require(not (folder / "benchmark").exists(), "Unexpected sanitizer benchmark")


def container(engine, image_id, user, folder, revision, *command):
    name = "flow-queue-" + uuid.uuid4().hex
    cmd = [engine, "run", "--rm", "--name", name, "--platform=linux/amd64",
           "--pull=never", "--network=none", "--cap-drop=ALL",
           "--security-opt=no-new-privileges", *user,
           "-v", f"{ROOT}:/flow:ro", "-v", f"{folder}:/exports:rw", "-w", "/flow",
           "-e", f"GITHUB_SHA={revision}", "-e", "CMAKE_BUILD_PARALLEL_LEVEL=2",
           "-e", "FLOW_QUEUE_ROUNDS=11", image_id, *command]
    with (folder / "container.log").open("w") as log:
        print(shlex.join(cmd), file=log, flush=True)
        try:
            sp.run(cmd, stdout=log, stderr=sp.STDOUT, check=True, timeout=2700)
        except (KeyboardInterrupt, sp.TimeoutExpired):
            sp.run([engine, "rm", "-f", name], timeout=30, check=False)
            raise


def run_cell(engine, image_id, user, folder, job, revision):
    folder.mkdir()
    container(engine, image_id, user, folder, revision,
              "bash", ".github/ci/queue-container.sh", *job.split("-"))
    validate(folder, job, revision)


def preflight(out, state, reuse):
    folder = out / "preflight"
    folder.mkdir()
    report = folder / "report.json"
    state.pop("jobs")
    state["status"] = "failed"
    try:
        require(state["engine"] == "podman" and os.getuid() != 0,
                "Preflight requires local rootless Podman")
        host = json.loads(sp.check_output(["podman", "info", "--format", "json"],
                                          timeout=60))["host"]
        state.update(rootless=host["security"]["rootless"], remote=host["serviceIsRemote"])
        require(state["rootless"] and not state["remote"], "Need local rootless Podman")
        image_id, user = image("podman", out, reuse)
        state["image_id"] = image_id
        container("podman", image_id, user, folder, state["revision"],
                  "python3", "-B", ".github/ci/queue-preflight.py")
        probes = json.loads((folder / "probes.json").read_text())
        expected = {f"{c}-{p}" for c in ("gcc", "clang") for p in ("asan", "lsan", "tsan")}
        require(set(probes) == expected and all(v == 0 for v in probes.values()),
                "Sanitizer preflight failed. See probe logs")
        state["status"] = "passed"
    except (Exception, KeyboardInterrupt) as error:
        state["error"] = str(error) or type(error).__name__
        raise
    finally:
        for name in ("probes", "environment"):
            path = folder / (name + ".json")
            if path.exists():
                state[name] = json.loads(path.read_text())
        report.write_text(json.dumps(state, indent=2) + "\n")
    print(report)
    return 0


def save(out, state):
    (out / "summary.json").write_text(json.dumps(state, indent=2) + "\n")
    table = ["# Flow queue", "", "| Job | Status | Seconds |", "|---|---|---:|"]
    for job, info in state["jobs"].items():
        table.append(f"| {job} | {info['status']} | {info.get('seconds', '-')} |")
    (out / "summary.md").write_text("\n".join(table) + "\n")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--engine", choices=["podman", "docker"])
    parser.add_argument("--out", type=Path, help="New directory outside the source tree")
    parser.add_argument("--job", choices=matrix(), help="Default: run the whole matrix")
    parser.add_argument("--image-id", help="Reuse a matching local image without a build or pull")
    parser.add_argument("--plan", action="store_true", help="List jobs only")
    parser.add_argument("--preflight-only", action="store_true",
                        help="Check rootless Podman and both sanitizer runtimes without running jobs")
    args = parser.parse_args()
    if args.preflight_only and (args.job or args.plan):
        parser.error("--preflight-only excludes --job and --plan")
    jobs = [args.job] if args.job else matrix()
    if args.plan:
        print("\n".join(jobs))
        return 0
    if not args.out:
        parser.error("--out is required")
    out = args.out.resolve()
    require(not out.is_relative_to(ROOT) and not out.exists(), "Use a fresh external output path")
    require(":" not in str(out) + str(ROOT), "Volume paths cannot contain ':'")
    require(platform.system() == "Linux" and platform.machine() == "x86_64", "Need native Linux x86-64")
    revision = os.environ.get("GITHUB_SHA") or sp.check_output(
        ["git", "-C", ROOT, "rev-parse", "HEAD"], text=True).strip()
    require(re.fullmatch("[a-f0-9]{40}", revision), "Expected full Flow commit SHA")
    engine = args.engine or ("podman" if shutil.which("podman") else "docker")
    out.mkdir(parents=True)
    state = {"revision": revision, "engine": engine, "patch_sha256": os.getenv("FLOW_PATCH_SHA256"),
             "recipe_sha256": recipe_digest(), "queue_sha256": sha(ROOT / "include/flow/ext/queue.hpp"),
             "jobs": {job: {"status": "pending"} for job in jobs}}
    if args.preflight_only:
        return preflight(out, state, args.image_id)
    save(out, state)
    try:
        require(shutil.which(engine), f"No local {engine} executable")
        image_id, user = image(engine, out, args.image_id)
        state["image_id"] = image_id
    except (OSError, ValueError, KeyError, IndexError, sp.SubprocessError) as error:
        state["setup_error"] = str(error)
        for info in state["jobs"].values():
            info["status"] = "blocked"
        save(out, state)
        raise
    for job, info in state["jobs"].items():
        print(f"Running {job} in {out / job}", flush=True)
        start = time.monotonic()
        info["status"] = "running"
        save(out, state)
        try:
            run_cell(engine, image_id, user, out / job, job, revision)
            info["status"] = "passed"
        except (Exception, SystemExit) as error:
            info.update(status="failed", error=str(error))
            print(f"{job} failed: {error}", file=sys.stderr)
        except KeyboardInterrupt:
            info["status"] = "interrupted"
            raise
        finally:
            info["seconds"] = round(time.monotonic() - start, 2)
            save(out, state)
    print((out / "summary.md").read_text())
    return int(any(info["status"] != "passed" for info in state["jobs"].values()))


if __name__ == "__main__":
    signal.signal(signal.SIGTERM, signal.default_int_handler)
    try:
        sys.exit(main())
    except (OSError, ValueError, KeyError, IndexError, sp.SubprocessError) as exc:
        sys.exit(str(exc))
