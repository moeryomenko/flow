+++
title = "Guides"
description = "Run a sender, compose work, control where it runs and reclaim the resources it uses."
template = "docs.html"
page_template = "doc-page.html"
sort_by = "weight"
weight = 20
+++

Start with the [quickstart](@/docs/get-started/quickstart.md) to create the
`build/quickstart` build tree and `build/quickstart-prefix` installation.
Run the commands below from the Flow repository root.

## Work with senders

- [Read your first result](@/docs/guides/first-value.md) to learn when a sender starts and how to unpack the value.
- [Compose a pipeline](@/docs/guides/pipelines.md) to choose between `then` and `let_value`.
- [Handle errors and stops](@/docs/guides/errors.md) to recover a value or pass the outcome to the waiting caller.

## Decide where work runs

- [Join two operations](@/docs/guides/scheduling.md) and move the final calculation to a specific loop.
- [Shut down a hosted loop](@/docs/guides/hosted.md) without leaving a driver blocked.
- [Submit a managed flow](@/docs/guides/managed.md) on a Linux host with the required I/O capabilities.

## Bound resource use

- [Handle a full queue](@/docs/guides/queue.md) and drain buffered items after closing it.
- [Reuse scratch storage](@/docs/guides/memory.md) once all allocations have been released.
