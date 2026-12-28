#!/usr/bin/env python3
"""Deterministic C++23 experiment: literal nested expressions, 1..32 calls.
Not an implementation-wide limit: only a historical control in this consumer.
"""
import argparse
from pathlib import Path

MAX_STEPS = 32

def generate():
    lines = ["#pragma once", "", "#include <cstddef>", "#include <utility>", "",
             "namespace flow::execution::detail {", "",
             "// Historical experiment, generated for tests only.",
             "// A bounded experiment, not full unbounded transformation conformance.",
             "inline constexpr std::size_t exact_transform_expression_limit = 32;", "",
             "template <class... Step> struct transform_expression_steps {};", "",
             "template <std::size_t Count> struct exact_transform_expression;", ""]
    for count in range(1, MAX_STEPS + 1):
        types = ", ".join(f"class S{i}" for i in range(count))
        params = ", ".join(f"S{i}" for i in range(count))
        expression = "std::forward<Source>(source)"
        for i in range(count):
            expression = f"typename S{i}::domain().transform_sender(typename S{i}::tag(), {expression}, environment)"
        lines += [f"template <> struct exact_transform_expression<{count}> {{",
                  f"  template <{types}, class Source, class Environment>",
                  f"  static constexpr decltype(auto) call(transform_expression_steps<{params}>,",
                  "                                       Source&& source, const Environment& environment)",
                  f"      noexcept(noexcept({expression})) {{",
                  f"    return {expression};", "  }", "};", ""]
    lines += ["} // namespace flow::execution::detail", ""]
    return "\n".join(lines)

if __name__ == "__main__":
    p = argparse.ArgumentParser()
    p.add_argument("output", type=Path)
    p.add_argument("--check", action="store_true")
    a = p.parse_args()
    expected = generate()
    if a.check:
        if a.output.read_text() != expected:
            raise SystemExit("generated header differs")
    else:
        a.output.parent.mkdir(parents=True, exist_ok=True)
        a.output.write_text(expected)
