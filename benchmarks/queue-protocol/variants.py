"""Reproduce the two pinned headers without a network or Git history."""
import hashlib
from pathlib import Path
import sys

# Only this block, two wrap points and the initial word differ in the parent.
# Taken from ae75f602bb813d5f6365cde54aac7aa8e3c68d3e.
OLD_WAIT = """  void publish_readiness() noexcept {
    // Only predicates matter to sleepers. A transition that returns to the
    // same state before a waiter wakes leaves it with nothing to do.
    const unsigned int state = closed_
                                   ? readable | writable
                                   : ((size_ == 0 ? 0U : readable) |
                                      (size_ == capacity() ? 0U : writable));
    if (state != readiness_.load(std::memory_order_relaxed)) {
      readiness_.store(state, std::memory_order_seq_cst);
      readiness_.notify_all();
    }
  }

  void wait_for_change(
      std::unique_lock<native_detail::detail::hosted_mutex> &lock) noexcept {
    const auto old = readiness_.load(std::memory_order_relaxed);
    lock.unlock();
    readiness_.wait(old, std::memory_order_acquire);
    lock.lock();
  }

"""


def replace(text, old, new):
    if text.count(old) != 1:
        raise SystemExit(f"Review the queue benchmark anchor {old!r}")
    return text.replace(old, new)


def check(text, value, expected):
    # Undo only the common notification workaround for historical validation.
    original = replace(text, f"readiness_.store({value}, std::memory_order_seq_cst);",
                       f"readiness_.store({value}, std::memory_order_release);")
    digest = hashlib.sha256(original.encode("utf-8")).hexdigest()
    if digest != expected:
        raise SystemExit(f"Unexpected queue.hpp SHA-256 {digest}, expected {expected}")


def modulo(text):
    for index in ("head_", "tail_"):
        text = replace(text, f"if (++{index} == capacity())\n      {index} = 0;",
                       f"{index} = ({index} + 1) % capacity();")
    return text


def instrument(text):
    text = replace(text, "      readiness_.notify_all();",
                   "      ++::metrics::notifications;\n      readiness_.notify_all();")
    return replace(text, "    lock.unlock();", "    ++::metrics::waits;\n    lock.unlock();")


def generate(source, out):
    current = source.read_text(encoding="utf-8")
    check(current, "0", "cc9c5e525d81d8fd98e82b67eac226d5c348cf3f30594e717c99db98161c2e2a")
    begin = current.index("  void publish_readiness()")
    end = current.index("  void deposit()")
    wrap = current[:begin] + OLD_WAIT + current[end:]
    wrap = replace(wrap, "readiness_{0};", "readiness_{writable};")
    parent = modulo(wrap)
    check(parent, "state", "5137f76ac7a1c60757a6ea2c9887f84b2a257b60e674b1846fd56075ad8bdf30")
    variants = {"parent": parent, "wrap": wrap, "arm": modulo(current),
                "commit": current, "count-parent": instrument(parent),
                "count-commit": instrument(current)}
    for index, (name, code) in enumerate(variants.items(), 1):
        header = out / name / "flow/ext/queue.hpp"
        header.parent.mkdir(parents=True, exist_ok=True)
        header.write_bytes((f"#define FLOW_QUEUE_OVERLAY_ID {index}\n" + code).encode())


if __name__ == "__main__":
    generate(*map(Path, sys.argv[1:]))
