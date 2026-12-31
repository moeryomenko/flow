"""Linux placement, process isolation and paired estimates for the private fixture."""
import hashlib
import json
import math
import os
from pathlib import Path
import platform
import re
import signal
import statistics
import subprocess
import time

CPU_ROOT = Path("/sys/devices/system/cpu")


class Unsupported(RuntimeError):
    pass


def check(ok, message):
    if not ok:
        raise ValueError(message)


def sha(path):
    with open(path, "rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def write(path, data):
    path.write_text(json.dumps(data, indent=2, allow_nan=False, sort_keys=True) + "\n")


def topology(cpus, allowed, root):
    check(len(cpus) == len(set(cpus)) == 5, "need five different CPU IDs")
    if any(c < 0 or c >= 1024 or c not in allowed for c in cpus):
        raise Unsupported(f"requested CPU is outside affinity or CPU_SETSIZE: {cpus}, allowed {sorted(allowed)}")
    records, cores = [], set()
    for c in cpus:
        cpu = root / f"cpu{c}"
        topo = cpu / "topology"
        try:
            if (cpu / "online").exists() and (cpu / "online").read_text().strip() != "1":
                raise Unsupported(f"CPU {c} offline")
            key = tuple(int((topo / k).read_text()) for k in ("physical_package_id", "core_id"))
            siblings = (topo / "thread_siblings_list").read_text().strip()
        except (OSError, ValueError) as err:
            raise Unsupported(f"cannot identify CPU {c}: {err}") from err
        if key in cores or min(key) < 0:
            raise Unsupported(f"need five distinct physical cores, invalid or shared core at CPU {c}")
        cores.add(key)
        records.append(dict(cpu=c, package=key[0], core=key[1], siblings=siblings))
    return records


def host(cpus):
    if platform.system() != "Linux" or platform.machine() != "x86_64":
        raise Unsupported("Linux x86_64 required")
    cpuinfo = Path("/proc/cpuinfo").read_text()
    models = sorted(set(re.findall(r"^model name\s*:\s*(.+)", cpuinfo, re.M)))
    if len(models) != 1 or not re.search(r"AMD Ryzen 7 7800X3D\b", models[0]):
        raise Unsupported(f"expected AMD Ryzen 7 7800X3D, got {models}")
    affinity = sorted(os.sched_getaffinity(0))
    return dict(model=models[0], kernel=platform.release(), parent_affinity=affinity,
                boot_id=Path("/proc/sys/kernel/random/boot_id").read_text().strip(),
                placement=topology(cpus, affinity, CPU_ROOT))


def estimate(values):
    xs = sorted(values)
    n = len(xs)
    tail, ci = 0, None
    for i in range(n // 2):
        tail += math.comb(n, i)
        if tail * 40 > 2**n:
            break
        ci = [xs[i], xs[-i - 1]]
    return dict(median=statistics.median(xs), pointwise_ci95=ci, by_block=values)


def execute(command, cpus, timeout, folder, receipt):
    mask = set(cpus)

    # A single-threaded Python parent. Only the child narrows its affinity.
    def pin_child():
        os.sched_setaffinity(0, mask)
        if os.sched_getaffinity(0) != mask:
            os._exit(77)

    with (folder / "samples.csv").open("xb") as data, (folder / "stderr.log").open("xb") as stderr:
        begin = time.monotonic_ns()
        process = subprocess.Popen(command, stdout=data, stderr=stderr, start_new_session=True,
                                   preexec_fn=pin_child, env={**os.environ, "LC_ALL": "C"})
        try:
            process.wait(timeout=timeout)
        except BaseException:
            if process.poll() is None:
                os.killpg(process.pid, signal.SIGKILL)
                process.wait()
            raise
        finally:
            receipt.update(process_elapsed_ns=time.monotonic_ns() - begin, returncode=process.returncode)
            write(folder / "receipt.json", receipt)
    if process.returncode:
        reason = (folder / "stderr.log").read_text(errors="replace")[-1200:]
        message = f"{folder.name}: exit {process.returncode} {reason}"
        if process.returncode == 77:
            raise Unsupported(message)
        raise ValueError(message)
