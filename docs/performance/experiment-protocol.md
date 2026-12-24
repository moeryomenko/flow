# Local paired research experiments

> Historical record: the experiments and tooling described below are no
> longer current procedures. See the [benchmark guide](../../benchmarks/README.md) for current use.

The research runner uses the native CPU fixture and the existing
`paired-score-plan-v1` and `paired-score-receipts-v1` interfaces. It reports
local research evidence. Release eligibility and thresholds remain governed
by the release scorer and its existing requirements.

Use a quiet host, a stable environment and the same absolute lock path
across checkouts. The default `/tmp/flow-performance.lock` coordinates
participants with a common filesystem namespace and access to that inode.
For multiple users or mount namespaces, provision an owner-controlled
location shared by all participants and pass it with `--lock`. Leave the
lock file in place between runs. Its device and inode are recorded. Schedule
builds, other benchmarks and other heavy workloads outside the run.

## Modes and evidence

The configuration pins the score plan, the native binary for each arm,
and the toolchain record. Each slot pins exact ledger bytes. Arm paths are
absolute and arm options are passed to the existing CPU replay CLI. The
runner retains the actual ledger bytes, copied toolchain record, execution
sidecars with monotonic times in ns, resource snapshots, stderr, raw captures
and their hashes. The evidence summary uses integer schema version 1.
During measurement, changes to affinity, cgroup placement or limits,
clocksource, or boot ID invalidate execution. PSI and resource observations
are available for investigating drift. Controlled runs still require
coordination with other host users.

Execution, qualification, and statistical status describe separate
observations. Contention on the shared lock leaves execution `NOT_RUN`.
An unsupported native fixture reports `UNSUPPORTED`. Invalid inputs,
interruption, timeouts and environment drift report `INVALID` and retain
evidence collected up to the interruption. The process group is terminated
and the child reaped before the lock is released when the controller
handles interruption or timeout. Exit codes are 0 for successful execution
with no statistical failure, 1 for a scored failure, 2 for unsuccessful
execution and 3 for inconclusive scoring.
