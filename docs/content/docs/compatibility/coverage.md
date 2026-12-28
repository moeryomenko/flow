+++
title = "Execution coverage and deviations"
description = "Read the recorded N5050 tests and identify the remaining compatibility limits."
weight = 30
+++

The [clause inventory](https://github.com/moeryomenko/flow/blob/main/docs/api/execution-v2-inventory.md)
maps N5050 to implementation files, P-series checks and observed deviations.
The C++26 baseline is [the June 2026 draft](https://github.com/cplusplus/draft/blob/8ab1a9b574d97fea3809a2885c7f41f5d60b93f6/source/exec.tex).
Flow implements a subset. Standard execution policies retain their identity.
Flow supplies its own sender and receiver types.

## Open boundaries

- P14/P15 check domain transformation viability and direct initialization.
  Chains continue past 32 calls. Across expression boundaries a prvalue
  can incur a move and a parameter or default argument can expire early.
  A borrow into an expired object is unsafe.
  See [the diagnostic boundary](https://github.com/moeryomenko/flow/blob/main/docs/api/execution-v2-inventory.md#domain-transformation-diagnostic-boundary).
- Automatic awaiter discovery can disagree with native overload resolution.
  With mixed overloads, expose a direct awaiter through an explicit
  `as_awaitable(Promise &)` member. See [awaitable discovery](https://github.com/moeryomenko/flow/blob/main/docs/api/execution-v2-inventory.md#awaitable-discovery).
- The inventory records LWG 4657, 4658 and 4659 as open at verification.
  They concern fallback placement, the start scheduler in `continues_on`
  and inline attributes. Check [the channel table](https://github.com/moeryomenko/flow/blob/main/docs/api/execution-v2-inventory.md#completion-placement-by-scheduler).
- P05 and the installed wait probes cover synchronous waits. Flow selects
  the default domain for unattributed senders and derives variant alternatives
  from the original sender. Both fan-in adaptors reject zero children.
  Bulk skips an empty range. An early stopped observer leaves a running
  child in place until retirement.

## Recorded checks

The [diagnostic repair through b77a61f](https://github.com/moeryomenko/flow/blob/main/docs/api/execution-v2-inventory.md#domain-transformation-diagnostic-boundary)
recorded these results for Linux source headers and installed packages.

| Toolchain | Portable C++23 | Portable C++26 | Strict C++26 | Clang-compat C++26 |
| --- | --- | --- | --- | --- |
| GCC 16.2.1 / libstdc++ | Pass | Pass | Pass | Requires Clang/libc++ |
| Clang 23.1.7 / libc++ | Pass | Pass | Capability probe fails | Pass |

For the Brno corrections, LWG 4359 requires a promise lvalue and LWG 4568
checks the spawned child's environment. See [subsequent corrections](https://github.com/moeryomenko/flow/blob/main/docs/api/execution-v2-inventory.md#subsequent-corrections-and-open-wording)
for test names and wording history.

## Resource dependencies

Hosted scheduling, I/O, vector dispatch, checked storage and the signal
slot reuse native machinery. The [remaining dependencies](https://github.com/moeryomenko/flow/blob/main/docs/api/execution-v2-inventory.md#remaining-native-dependencies)
identify the installed tests. For legacy vocabulary, start with the
[migration table](@/docs/compatibility/migration.md).
