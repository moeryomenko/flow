"""Fail closed if LSan cannot stop threads or if the leak went unnoticed."""
from pathlib import Path
import subprocess
import sys


def check(status, log):
    expected = ("ERROR: LeakSanitizer: detected memory leaks",
                "Direct leak of 123 byte(s) in 1 object(s)")
    if (status != 23 or not all(text in log for text in expected)
            or log.count("Direct leak of ") != 1 or "Indirect leak of " in log
            or "fatal error" in log or "does not work under ptrace" in log):
        raise SystemExit(f"Leak probe failed (exit {status}). Expected a 123-byte LSan report.\n{log}")


if __name__ == "__main__":
    exe, reports = sys.argv[1:]
    result = subprocess.run([exe], capture_output=True, timeout=30, text=True)
    log = result.stdout + result.stderr
    (Path(reports) / "leak-probe.log").write_text(f"exit={result.returncode}\n{log}")
    check(result.returncode, log)
    print("LeakSanitizer detected the expected 123-byte leak in the control process")
