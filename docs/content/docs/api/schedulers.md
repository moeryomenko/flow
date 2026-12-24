+++
title = "Schedule and transfer work"
description = "Choose a driver and check where each completion can run."
weight = 13
+++

Use `<flow/execution.hpp>` and `flow::execution` for named loops and
transfers. The [scheduling example](@/docs/guides/scheduling.md) runs
two drivers and adds their values on the left loop.

## Choose a driver

| Context | Placement and progress |
| --- | --- |
| `inline_scheduler` | Completes on the caller. The value query delegates to the current scheduler. |
| `run_loop` | One FIFO driver polls stop. A stoppable environment can produce stopped. An unstoppable environment gives empty success only. |
| `hosted_run_loop` | The driver delivers value and stopped. Keep it running through submitted work. |
| `fixed_thread_pool` | A worker handles accepted work. Pre-stop, a closed pool, capacity exhaustion or a busy publication gate can complete inline. |
| `get_parallel_scheduler()` | The first call creates the default hosted pool. A full queue or scratch allocation failure reports an inline exception. Submission can take a mutex and makes one reservation attempt. |

For hosted bindings, include `<flow/execution/hosted.hpp>` and link
`flow::execution_hosted`. Keep the owner alive through borrowed handles.
For a named loop, `finish()` can precede `run()`. The driver drains queued
work and submissions from draining operations before retirement. Stop
submitting once the driver returns. See [hosted shutdown](@/docs/guides/hosted.md).

## Transfer a completion

`starts_on` schedules a child's start. `continues_on` starts upstream,
captures the completion and schedules delivery. A scheduling failure takes
precedence over the captured outcome. The two forms of `on` use the
receiver's start scheduler or the child's value scheduler for the return
trip. Query placement per channel. An inline rejection can prevent a common
stopped placement.

[Execution contexts](https://github.com/moeryomenko/flow/blob/main/docs/api/execution-v2.md#execution-contexts) ·
[Parallel backend and replacement](https://github.com/moeryomenko/flow/blob/main/docs/api/execution-v2.md#parallel-scheduler-and-replacement) ·
[Hosted resources](https://github.com/moeryomenko/flow/blob/main/docs/api/hosted.md) ·
[Placement by scheduler](https://github.com/moeryomenko/flow/blob/main/docs/api/execution-v2-inventory.md#completion-placement-by-scheduler)
