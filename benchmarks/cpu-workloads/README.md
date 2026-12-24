# Native CPU workloads

Build this standalone Linux project against an installed `flow::runtime`.
The [benchmark guide](../README.md) shows the build command. Enable
`BUILD_TESTING` and set `FLOW_UT_INCLUDE` to run the producer clock tests.

The replay executable reads a whitespace-separated ledger on standard input.
Choose two distinct logical CPUs allowed by the process affinity mask. This
example uses CPUs 2 and 3, with no sibling workload.

```sh
build/cpu-workloads/flow-cpu-workloads 2 3 -1 observe demand warm none 64 <<'EOF'
10000000 42 1024 1 4 1 0 0
0 0 ts 0
EOF
```

The header specifies the window in nanoseconds, seed, element count, chain
count, hops, offer count, hold count and producer pause in nanoseconds.
Each offer specifies a sequential ID, scheduled offset in nanoseconds,
operation and one starting position per chain. The JSON result goes to
standard output. Set `SCHED_FLOW_PRODUCER_DIAG=1` to collect producer
timing records on standard error.

See the [scheduler latency](scheduler-latency.md) and
[queue contention](queue-contention.md) notes for the original experiments.
