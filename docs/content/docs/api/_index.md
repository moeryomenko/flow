+++
title = "API reference"
description = "Choose an execution algorithm, a storage contract or a runtime resource."
template = "docs.html"
page_template = "doc-page.html"
sort_by = "weight"
weight = 30
+++

| What do you need to decide? | Start here |
| --- | --- |
| How does a sender deliver a value, an error or a stop? | [Execution](@/docs/api/execution.md) |
| Which service moves bytes or runs a graph? | [Runtime and I/O](@/docs/api/runtime.md) |
| When can a buffer be reused? | [Memory](@/docs/api/memory.md) |

For [operation state](@/docs/api/operations.md), [composition](@/docs/api/composition.md),
[schedulers](@/docs/api/schedulers.md), [scopes](@/docs/api/scopes.md) and
[extensions](@/docs/api/extensions.md), start with the operation you need.

Use the [component table](@/docs/get-started/components.md) to match each header to an installed CMake target. The detailed contracts linked throughout this section describe the source tree on `main`. Check the same files at your installed revision when working with an older build.
