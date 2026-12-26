"""Generate a private single-TU overlay. Refuse ambiguous probe sites."""
from pathlib import Path
import sys

source, dest = map(Path, sys.argv[1:])
text = source.read_text(encoding="utf-8")
sites = (
    ("    lock.unlock();", "before_wait(wanted, readiness_)"),
    ("    readiness_.wait(wanted, std::memory_order_acquire);", "after_wait(wanted)"),
    ("      readiness_.notify_all();", "notified(waiting)"),
    ("    queue.publish(*this);", "registered()"),
    ("    [[maybe_unused]] auto active = self.pin();", "dispatching()"),
)
for marker, hook in sites:
    if text.count(marker) != 1:
        raise SystemExit(f"Review probe {hook}: expected one occurrence of {marker!r}")
    call = marker[:len(marker)-len(marker.lstrip())] + "::probe::" + hook + ";"
    lines = [call, marker] if hook == "registered()" else [marker, call]
    text = text.replace(marker, "\n".join(lines))
dest.parent.mkdir(parents=True, exist_ok=True)
dest.write_text("#define FLOW_QUEUE_PROBE_HEADER 1\n" + text, encoding="utf-8")
