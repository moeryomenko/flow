# Optional Highway affine reference

> Historical record: the experiments and tooling described below are no
> longer current procedures. See the [benchmark guide](../README.md) for current use.

Configure the local CPU benchmark build with an exact installed
Highway version.

```sh
cmake -S benchmarks/cpu-workloads -B "$cpu_build" -G Ninja \
  -DCMAKE_PREFIX_PATH="$prefix" \
  -DSCHED_FLOW_HIGHWAY_REFERENCE_VERSION="$(pkg-config --modversion libhwy)"
cmake --build "$cpu_build" --target \
  flow-vector-flow flow-vector-highway --parallel 2
```

Both arms apply the same temporal-store affine transform to
4,096 float elements per round, alternating the input and output
buffers. A scalar reference verifies every final element. Flow
calls the installed AVX2 kernel directly after checking ISA support.
Highway dynamically chooses a supported target and reports its lane
count. The results characterize these kernel paths and exclude
scheduler admission, dispatch and completion delivery.

Use the same pinned design and runner described in
[allocator-reference.md](../memory/allocator-reference.md), with
`"component": "vector"`, `vector` as the arm identity key, and
`"highway"` as the external arm. The runner records and verifies
the loaded Highway object digest.
