# Agent execution

Follow the [development cycle](../AGENTS.md#development-cycle) for every task.
Use [flow-bench](../benchmarks/README.md) for the local before and after runs.
One pair covers the task, including its child tasks. Preserve the raw runs
and profiles under `.agent/tasks/<BEAD_ID>/` and keep them local.

## Plan

Inspect the working tree, instructions and affected tests. Use Beads for
task state. Claim ready work before implementation. If Beads is unavailable,
report the blocker. Get approval before installing tools, initializing Beads
or changing hooks.

For routine work, use one task. For substantial work, record a root task
and bounded children with stable acceptance checks. Add dependencies only
where a child consumes another result. Check the graph with `bd dep cycles`
and `bd graph check`. Present it for approval before implementation.
Reuse an approved graph and confirm material changes to its scope.

## Work

Measure the starting revision before editing. Choose workloads that exercise
the affected path. When a profiler or workload is unavailable, record the
reason and continue with the available checks.

Use isolated worktrees under `.worktrees/` and separate sessions for workers
and verifiers. Use the built-in OpenCode worktree and session tools or an
agreed alternative. Verify each worker's checkout before edits. The lead
records the assignment, base revision, worktree and worker identity in Beads.
Keep builds separate. The lead reviews and integrates scoped changes on
`main` and owns shared decisions. Follow [commit rules](../AGENTS.md#commit-formatting)
and the authorized scope. Keep temporary files in the workspace.

## Verify

Run the checks relevant to the change. For substantial work, a fresh verifier
checks the exact candidate in its own worktree. Record the command, revision
and result for each acceptance check in Beads. Correct failures and rerun
affected checks. Preserve unrelated work. On resumption, reconcile the
tracker, worktrees and available results.

Repeat the local measurement and profile on the final revision. Compare
the runs and explain the observed changes and limits. Include the relevant
test results and links to the local reports. No fixed speed target, external
score or release procedure applies to this cycle.

Close accepted children after integration and the root after the final checks.
Report unresolved failures and keep affected tasks open. Publish or push
only with explicit approval.
