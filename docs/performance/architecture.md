# Performance engineering architecture

The private Linux benchmark tool keeps measurement, comparison and profiling
outside the installed library. It runs workload cases in independent child
processes, retains raw child records and records one median per process.
The offline comparison and report consume retained artifacts. Each task
uses a pair of local runs and profiles. A profile links to its run and
the comparison uses the unprofiled measurements.

See the [benchmark guide](../../benchmarks/README.md), the
[native CLI guide](../../benchmarks/support/cli/README.md), and
[profiling](profiling.md) for current commands. The other documents in this
directory describe historical investigations and their original context.
