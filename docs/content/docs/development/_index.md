+++
title = "Development"
description = "Set up local checks and measure a change."
template = "docs.html"
page_template = "doc-page.html"
sort_by = "weight"
weight = 50
+++

To build an application with Flow, start with the
[installation guide](@/docs/get-started/installation.md). For work on
Flow itself, use [the test setup](@/docs/development/testing.md) and
[component checks](https://github.com/moeryomenko/flow/blob/main/docs/component-tests.md).

For a performance change, follow the [local comparison workflow](@/docs/development/performance.md).
The [Clang recipe analyzer](https://github.com/moeryomenko/flow/blob/main/docs/compiler.md)
generates checked graph and kernel descriptions from annotated C++23.

## Format C and C++ sources

Use the [native formatter](https://github.com/moeryomenko/flow/blob/main/tools/native-format/README.md)
for the strict clang-wsl workflow, toolchain pins and pre-commit setup.
Format tooling has its own build directory and dependencies.

For repository changes, follow the [agent execution protocol](https://github.com/moeryomenko/flow/blob/main/docs/agent-execution.md).
The [design specifications](https://github.com/moeryomenko/flow/tree/main/specs)
record the underlying contracts.

## Work on the docs

See [the author's guide](https://github.com/moeryomenko/flow/blob/main/docs/README.md)
for preview, example checks and Pages deployment.
