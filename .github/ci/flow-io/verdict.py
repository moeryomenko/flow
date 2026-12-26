#!/usr/bin/env python3
"""Reject missing, skipped, duplicate or uninstrumented Flow io_uring tests."""
import json
import re
import shlex
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

REQUIRED = {
    "flow.uring-hybrid": ("flow-uring-hybrid-test", []),
    "flow.uring-retirement": ("flow-uring-retirement-test", []),
    "flow.uring-file-admission": ("flow-uring-retirement-test", ["file-admission"]),
    "flow.uring-send-model": ("flow-uring-send-test", []),
    "flow.uring-native": ("flow-uring-native-test", ["local"]),
    "flow.net-sockets": ("flow-net-test", []),
    "flow.net-zero-copy-send": ("flow-net-test", ["zero-copy"]),
}
FILES = ["src/io/uring/native.cpp", "src/io/uring/ring.cpp", "src/net/sockets.cpp",
         "tests/io/uring_hybrid.cpp", "tests/io/uring_native.cpp",
         "tests/io/uring_retirement.cpp", "tests/net/sockets.cpp", "tests/io/uring_send.cpp"]
MODES = {"asan": "address", "ubsan": "undefined", "tsan": "thread", "plain": None}

def need(ok, msg):
    if not ok:
        raise ValueError(msg)

def prepare(ev, compiler, profile):
    need(re.search(r"^kernel-nop-ok liburing=2\.15 ", (ev/"probe.log").read_text()), "NOP probe failed")
    tests = json.loads((ev/"catalog.json").read_text())["tests"]
    for name, (binary, args) in REQUIRED.items():
        matches = [t for t in tests if t["name"] == name]
        need(len(matches) == 1, f"missing or duplicate {name}")
        t = matches[0]
        cmd = t["command"]
        need(Path(cmd[0]).name == binary and cmd[1:] == args, f"wrong command {name}")
        need(not any(p["name"] == "DISABLED" and p["value"] for p in t.get("properties", [])),
             f"disabled {name}")
    commands = json.loads((ev/"compile_commands.json").read_text())
    mode = MODES[profile]
    for f in FILES:
        matches = [v for v in commands if v["file"].endswith("/"+f)]
        need(len(matches) >= 1, f"missing compilation of {f}")
        for v in matches:
            args = v.get("arguments") or shlex.split(v["command"])
            exe = Path(args[0]).name
            family = {"gcc": "g++", "clang": "clang++"}[compiler]
            need(exe == family or exe.startswith(family + "-"), f"unexpected compiler {exe}")
            flags = [x for x in args if x.startswith("-fsanitize=")]
            need(flags == ([] if not mode else ["-fsanitize="+mode]), f"wrong sanitizer {f} {flags}")
            need(not any(x.startswith("-fno-sanitize=") for x in args), f"disabled sanitizer {f}")
    (ev/"required.txt").write_text("".join(x+"\n" for x in REQUIRED))

def check(ev, status):
    need(status == 0, f"CTest exit {status}")
    root = ET.parse(ev/"results.xml").getroot()
    cases = list(root.iter("testcase"))
    need(len(cases) == len(REQUIRED) and {c.get("name") for c in cases} == set(REQUIRED),
         "incomplete, duplicate or extra test case")
    for c in cases:
        name = c.get("name")
        need(c.get("status") in {"run", "passed"} and
             not any(c.find(t) is not None for t in ("failure","error","skipped")),
             f"did not pass {name}")
    log = (ev/"ctest.log").read_text(errors="replace")
    need("startup manifest flags=" in log and "native wake publication" in log,
         "no real native startup/teardown evidence")
    for marker in ["flow-io: repeated native density passed",
                   "flow-io: sparse native read passed", "flow-io: sparse socket close passed"]:
        need(marker in log, "missing execution marker "+marker)
    zc = re.search(r"development loopback: 3 SEND_ZC results, ([0-3]) notifications", log)
    need(zc and "SEND_ZC unavailable" not in log, "no real SEND_ZC results")
    need(not re.search(r"(?:ERROR|WARNING|SUMMARY): (?:Address|Leak|Thread|UndefinedBehavior)Sanitizer|runtime error:",log),
         "sanitizer diagnostic")
    return {"tests": sorted(REQUIRED), "zc_notifications": int(zc[1])}

if __name__ == "__main__":
    stage, directory, compiler, profile, *more = sys.argv[1:]
    ev = Path(directory)
    report = dict(compiler=compiler, profile=profile, stage=stage, passed=False)
    try:
        prepare(ev, compiler, profile)
        if stage == "check":
            report.update(check(ev, int(more[0])), passed=True)
        else:
            need(stage == "prepare", "bad stage")
    except Exception as error:
        report["reason"] = str(error)
        raise
    finally:
        (ev/"verdict.json").write_text(json.dumps(report, indent=2)+"\n")
        print(json.dumps(report))
