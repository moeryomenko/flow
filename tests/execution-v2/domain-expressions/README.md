# Installed domain expression tests

The manual workflow in `.github/workflows/flow-domain-installed.yml` takes
the evaluator diff from the checked-out candidate relative to Flow
`3f84ecd0460e8e01f2c964262f6215706f34420f`. It applies that one header
change in a fresh detached worktree. The standalone tests live in the
candidate checkout. The producer uses neither the checkout's headers nor
the old generated helper. The consumer links the relocated installation's
`flow::execution` target.

Use a Linux runner with CMake 4.4+, Python 3.9+, Ninja, Git, the qualified
GCC and Clang toolchains, their sanitizer runtimes and both standard
libraries. Set `FLOW_UT_INCLUDE` to the verified Boost.UT include directory
used by the repository's tests. The lab comes from the supplied
`flow-domain-transform-kit.zip`. Its third-party headers are unnecessary.

To run one cell locally from the candidate checkout, use a fresh output
directory. This example assumes the candidate is the uncommitted header
patch on the pinned base.

```sh
base=3f84ecd0460e8e01f2c964262f6215706f34420f
root=$(mktemp -d "$PWD/.worktrees/domain.XXXXXX")
git diff --no-ext-diff --binary "$base" -- include/flow/detail/execution/domains.hpp > "$root/change.patch"
git worktree add --detach "$root/source" "$base"
git -C "$root/source" apply --check "$root/change.patch"
git -C "$root/source" apply "$root/change.patch"
python3 -B tests/execution-v2/domain-expressions/ci/run_installed.py \
  --source "$root/source" --build "$root/build" --results "$root/results" \
  --family gcc --compiler g++ --standard 23 --profile portable --sanitizer address
```

| Family | Library | Profile | Standards |
| --- | --- | --- | --- |
| gcc | libstdc++ | portable | 23, 26 |
| gcc | libstdc++ | strict | 26 |
| clang | libstdc++ | portable | 23, 26 |
| clang | libc++ | clang-compat | 26 |

Run each configuration with `none`, `address`, `undefined` and `thread`
separately. Leak detection is enabled for ASan. The runtime smoke starts
a thread. The expression tests are sequential and do not establish race
freedom for concurrent protocols.

The two Python generators write independent literal oracles and a
historical bounded control into the consumer's binary directory.
Only `expression-helper` sees the control include directory. It exercises
throwing start constructors as well as throwing completion constructors.
The public scenarios use nonthrowing domain constructors. They inject
exceptions into every call of the short chain, including both start
calls. A separate 36-call scenario checks the lifetime of constructor
default arguments without relying on by-value parameter destruction.

Read `result.json` first. The command logs and JUnit show the first failed
phase and all executed cases. The trace pairs in `traces/` use integer
event kinds in the order declared in `tests/trace-fixture.hpp`. A trace
mismatch fails CTest. The 33, 36 and 67 call cases include both fixed
points. The 36-call unwind trace throws at step 31. The public suite also
compares throws at steps 30 through 35 and an immovable 36-call chain.

The [35-call counterexample](tests/public-calls35.cpp) builds directly
against the installed package without generated inputs. Both move
constructors count moves. Only their exception specifications differ.
The literal expression observes zero moves and 33 live default arguments
before the last fixed point. Both counts must agree with the public call,
and all guards must be gone after each expression. Run
`ctest --test-dir <consumer> -R public-long-chain-calls35 -V` to see
both comparisons.

The installed evaluator builds a type-only plan of domains and tags for
both phases. It emits their calls in one expression through 255 calls.
Forwarding the initial argument uses one more level of parentheses. This
fits the default Clang parser depth. The plan pads shorter expressions
on the input side so no extra function receives an intermediate prvalue.

At 256 calls and above Flow retains the segmented fallback. A split can
add a move or retire a default argument early. CMake generates independent
literal controls for 254 through 258 calls using
[`p0-domain.cpp.in`](../contracts/p0-domain.cpp.in). Only these controls
use extra Clang parser depth to compile the literal and its surrounding
`noexcept`. Failures remain visible in CTest, including the first split
at 256. Passing the shorter cases cannot establish arbitrary-length
expression equivalence.

## Portable literal comparisons

The separate `flow-domain-oracles.yml` workflow runs the
[shared Boost.UT cases](shared-oracles/) against the installed package.
Its 16 configurations cover GCC and Clang, C++23 and C++26, and the same
four sanitizer settings. To run a cell, use the command above with
`--oracles`, the portable profile and fresh build and results directories.

Each of the 13 cases runs once as a literal control and once against the
public API. The actual probe also evaluates the literal expression with
the same toolchain. It records both traces in a JSON report. CTest fails
on differences in event order, move count, copy count, result type,
exception specification or cleanup.
The driver checks the revision 3 literal digest and retains
the reports and JUnit output even when these comparisons fail.

The three standalone programs in [repro](shared-oracles/repro/) check the
returned move count, the number of live default arguments at start and
the exception specification. Each has a literal control. The actual
exception specification must also match at compile time.
