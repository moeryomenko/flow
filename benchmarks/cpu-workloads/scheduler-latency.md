# Linux scheduler latency attribution

> Historical record: the experiments and tooling described below are no
> longer current procedures. See the [benchmark guide](../README.md) for current use.

`scheduler_trace.scheduler_record_command` constructs a scheduler
tracepoint recording on an explicit CPU set with `CLOCK_MONOTONIC`.
Decode a dedicated recording with the following command.

```sh
perf script -i scheduler.data -F time,event,trace --ns --show-lost-events
```

The parser selects task IDs from each tracepoint payload. A wakeup is
associated with the target task rather than the task that emitted the
tracepoint. Trace qualification needs CPU coverage for worker execution,
migration and wakeup sources, plus known trace boundaries and a loss
check. A restricted capture can miss wakeups emitted outside its CPU
set. Such a capture is insufficient for causal attribution.

The evaluator consumes a single operation, timestamps for the worker
that received it at dispatch, and that worker's ordered trace. Time
before dispatch counts as runtime wait. Runnable delay between dispatch
and body entry, and runnable preemption inside the body, count toward
Linux scheduler wait. On-CPU time inside the body counts as execution.
Completion delivery is measured from body exit to completion. The
four durations sum to the submission-to-completion latency. Unknown
state, trace loss, and blocking inside the body invalidate this model.

The saturated-SMT adapter joins audited `successor-mixed-tid-v1`
receipts to decoded kernel events under an independently verified common
PID and monotonic clock namespace. It checks matching worker TIDs at
body entry and exit, rejects duplicate or overlapping receipts on the
same worker, and retains per-operation durations plus per-class medians.
The native terminal callback is the completion boundary for this
adapter. Runnable time before the runtime's dispatch marker remains
part of runtime wait because the work has not been assigned to that
specific worker yet. Dispatch and both body timestamps must occur while
the linked worker is on CPU. Timestamp ties at context switches are
permitted.

The local probe could not read scheduler tracepoints with the available
permissions, so live attribution is `NOT_RUN`.

Use `--case external-contention` for a fixture-owned competitor with
the same process priority, or `--case mixed-priorities` to increase the
competitor's nice value by five. Both variants pin the workload and
competitor to one logical CPU and require the competitor to accumulate
CPU ticks during the fixture invocation. The runner verifies the actual
CPU mask and nice value and reaps the competitor on completion.
