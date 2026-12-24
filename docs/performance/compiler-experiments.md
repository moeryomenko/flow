# Compiler experiments

> Historical record: the experiments and tooling described below are no
> longer current procedures. See the [benchmark guide](../../benchmarks/README.md) for current use.

The compiler build driver uses the checked-in Clang preset and creates
its own runtime build, install prefix, and benchmark build. Each
manifest identifies the actual toolchain, source digest, flags,
archive and binary digests, and compilation database.

Other variants are `full-lto`, `pgo-instrument`, and `pgo-use`.
The ISA-specific objects retain their target-local isolation flags.
Use the same Clang and LLD for both arms. The existing default
runtime and package builds are separate from these experimental prefixes.

Train the instrumented build with a separate cohort and retain the
merged profile digest.

The evaluation runner verifies both build manifests have the same
source and toolchain. New source pins include shared adapter CMake
inputs. The archived experiments used an earlier pin that omitted
those two inputs. The build did not enable the optional release
binding that uses the generated adapter source. The runner checks
each pair's useful-work checksum,
alternates the ordering, and measures throughput and CPU cost.
For a PGO candidate supply the exact training receipt and digest to
verify profile provenance and independent seeds.

All build, training and measurement commands use the same host lock.
Training records are diagnostic only.

Use the diagnostics driver to archive the lifecycle binary's section
sizes, selected symbol sizes and disassembly, plus an LLVM MCA model
of the AVX2 affine multiply-add-store body.

The modeled block excludes the loop and store-policy branch, MXCSR
setup, tails, cache misses and scheduler costs. Its estimate describes
instruction throughput in the model. The report records whether
LLVM BOLT is available on the host.
