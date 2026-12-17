"""Require an actual guard abort, including progress before a late failure."""

import resource
import signal
import subprocess
import sys

resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
result = subprocess.run(sys.argv[1:], capture_output=True)
expected = b"Sched-Flow execution profiles are incompatible\n"
if len(sys.argv) > 2:
    expected = b"first-loaded\n" + expected
if result.returncode != -signal.SIGABRT or result.stderr != expected:
    raise SystemExit(f"Unexpected profile mismatch result {result!r}")
