# Flow agent rules

These rules apply throughout this repository. Keep changes scoped to the
requested task and preserve unrelated work.

## Development cycle

Use the [local benchmark workflow](benchmarks/README.md) for every task.

1. Before editing, run `flow-bench` on the starting revision and capture a
   profile of the same workload. Use the affected cases or the default smoke
   suite for general changes. Keep the timings and profiles under
   `.agent/tasks/<BEAD_ID>/`.
2. Make the smallest useful change. Run the relevant correctness tests and
   check the affected build, package or documentation.
3. Repeat the same cases and profiles with the same settings. Compare the
   local runs with `flow-bench compare`. Report the change, uncertainty,
   profile observations and any unavailable measurements in the task.
   Keep profiling separate from timing. Use the starting revision as the
   baseline. A performance difference is information for the developer.

## Project overview

Flow is a C++23 scheduling library distributed as a CMake package. The
library's public API and its installable package are the product: consumers
build against installed headers and imported targets, not against this source
tree.

- Treat the public API as a compatibility surface. Document deliberate
  changes and avoid incidental breakage.
- Keep the library usable as a dependency: no consumer-specific code, no
  hidden or unpinned downloads, no build-tree paths in exported interfaces.
- Record user-visible changes and API breaks in the changelog.
- Domain behavior (scheduling policy, ordering guarantees, performance
  contracts) belongs in `docs/` and the design spec. Do not infer missing
  behavior; record assumptions explicitly.

If a statement here conflicts with an approved design spec, the spec wins for
that topic and this file must be updated to match.

## Repository layout

```text
include/flow/   installed public headers
src/                  implementation and private headers
tests/                unit, integration, and consumer tests
examples/             buildable usage examples (not installed)
cmake/                reusable CMake modules and package templates
docs/                 design, API, and usage documentation
README.md             build, install, and consumption instructions
CHANGELOG.md          user-visible changes, including API breaks
CMakeLists.txt        thin orchestrator
CMakePresets.json     checked-in configure/build/test presets
```

- Keep every public header under `include/flow/`; everything else is
  implementation detail.
- Put component targets near their sources and reusable CMake modules under
  `cmake/`. Do not accumulate logic in the root `CMakeLists.txt`.
- Do not commit generated files, build trees, or `CMakeUserPresets.json`.

## Commit formatting

Follow Scoped Commits: <https://scopedcommits.com/>. Do not substitute Conventional Commits.

```text
<scope>: <imperative description>

Explain why the change is needed and any non-obvious consequences.

Assisted-By: LLM
Signed-off-by: Name <email>
```

- Use a real subsystem directory name as the scope, for example `core`,
  `scheduler`, `include`, `cmake`, `docs`, `tests`, or `ci`. Use `flow` for
  repository-root changes and `treewide` for cross-cutting changes.
- Do not use type prefixes such as `feat:`, `fix:`, `chore:`, `refactor:`,
  or `style:`. The subsystem scope is the classifier.
- Use imperative mood. Describe what changed in the subject and why in the
  body. Each commit must contain one coherent change.
- Limit the entire subject, including scope and separator, to 50 characters.
- Wrap every body line to at most 72 characters.
- Do not use emojis, vague subjects (`update`, `fix`, `wip`), or conversation
  fragments (`as discussed`, `address feedback`, `try again`).
- Include `Assisted-By: LLM` and a populated `Signed-off-by` trailer.
- Use `git commit --signoff`; Git must generate the sign-off from the
  configured committer identity. Never invent an identity or leave it empty.
  If no valid identity is configured, stop before committing.

Example (subject: 41 characters):

```bash
git commit --signoff \
  -m "cmake: export installable package targets" \
  -m "Let consumers link flow::core from a prefix." \
  -m "Assisted-By: LLM"
```

Validate the proposed message before committing. After committing, verify
actual subject and body lengths (these commands must print nothing):

```bash
git log -1 --format=%s | awk 'length > 50'
git log -1 --format=%b | awk 'length > 72'
```

Inspect the trailers with `git log -1 --format=%B`. Do not commit or push
unless requested. Stage explicit paths only, inspect `git diff --cached`
and `git status` before committing, and never include another agent's work.
Do not use `git add .`, `git add -A`, destructive resets/cleanups, stashing,
force pushes, or `git commit --no-verify`.

- Never stage or commit `.agent/` or any of its contents, including task
  measurements, profiles and logs. These artifacts remain local-only.
- Keep `/.agent/`, `.opencode`, `plans` in the repository `.gitignore`. Do not bypass this rule
  with `git add --force`; inspect staged paths before every commit.

## Public API and compatibility

- `include/flow/` is the API. Anything a consumer can name is part of
  the contract, including macros, inline functions, default arguments, and
  template specializations.
- Use `#pragma once` in headers. The opt-in execution API uses
  `flow::execution`. Resources use `flow` and its subsystem namespaces.
  The graph API uses `flow::graph` in `<flow/graph.hpp>`. Prefix public
  macros with `FLOW_`.
- Do not expose third-party types, build-specific switches, or standard
  library implementation details in public headers. Wrap a dependency in a
  first-party type before it becomes part of the API.
- Follow Semantic Versioning: breaking changes bump the major version,
  additive API bumps the minor, fixes bump the patch. Record each public
  change in the changelog.
- Deprecate before removing. Mark the entry point with
  `[[deprecated("use X")]]`, document the replacement, and keep it for at
  least one minor release before removal.
- The owner approved a one-time exception for the Flow naming migration
  before external adoption. Replace the old names directly and rebuild all
  clients and plugins together.
- Document thread-safety, error reporting, ownership, and lifetime rules for
  every public type and function. Do not leave concurrency guarantees
  implicit.
- Keep ABI promises deliberate. If a release series promises ABI stability,
  use opaque implementations (pimpl or handles) and check the ABI before
  release. Otherwise state that ABI stability is not promised.
- No `using namespace` directives or anonymous namespaces in headers.
- Every public declaration needs a test and a reference documentation entry.
  Examples are compiled by the build so they cannot rot.

## Dependencies

- Prefer the standard library. Add a dependency only when it clearly beats a
  local implementation and the maintenance cost is accepted.
- Keep third-party code out of public headers and link it `PRIVATE` unless it
  is genuinely part of the API, in which case wrap it.
- Record the license and provenance of every pinned dependency. Do not vendor
  prebuilt binaries or copy libraries into the source tree.
- For approved source fetching, use `FetchContent_Declare` with
  `FetchContent_MakeAvailable`, immutable revisions or verified archive
  hashes, and the documented dependency-provider mechanism when applicable.
  Do not use deprecated population recipes, moving branches, hidden
  downloads, or configure-time builds.

## C++ conventions

- Write C++23 that builds with the checked-in presets on GCC, Clang, and
  MSVC. Do not depend on compiler extensions in first-party code.
- Use the strict [clang-wsl workflow](tools/native-format/README.md#format-c-and-c-sources)
  for agent verification and CI. Prepare formatting inputs through the
  driver in each worktree. Reserve WSL-only fallback for explicit local
  runs. Check formatting and run clang-tidy before committing.
- Enable a documented warning set on first-party targets, and treat warnings
  as errors in CI. Do not export the warning set to consumers.
- Group related declarations, setup, operations, assertions, and cleanup
  with blank lines. Separate CMake targets and their configuration blocks.
  Use the same layout in new sources and reviewed changes.
- Use RAII and value semantics. Do not use owning raw pointers or manual
  `new`/`delete`. Mark single-argument constructors `explicit`.
- Keep headers self-contained and include what you use. Prefer the standard
  library over platform-specific APIs.
- Use `std::chrono` types instead of bare numeric time units.
- Document allocation, blocking, and exception behavior for any API used on
  a scheduling hot path.

## Task tracking

Use Beads for task state. Read the [execution protocol](docs/agent-execution.md)
before substantial work or delegation. For substantial work, agree on the
graph before implementation. Use separate worktrees and sessions for workers
and verifiers. Record the checks and comparison on the task.

## CMake baseline and references

- Require CMake **4.4 or newer** for first-party builds. Start the root
  `CMakeLists.txt` with `cmake_minimum_required(VERSION 4.4)`, then declare
  `project(Flow VERSION … LANGUAGES CXX)`. Enable other languages
  only when needed.
- Keep the version in `project()`. Generate any version header from
  `PROJECT_VERSION`; do not duplicate the number across sources and docs.
- Pin a tested 4.4 patch release in CI/tool provisioning. Do not lower the
  minimum or add legacy compatibility branches to accommodate an old host.
- Use the documented features available in 4.4 when they simplify the build.
  Do not invent APIs or add complexity merely to demonstrate a new feature.
- Keep policies introduced through 4.4 at `NEW`, as established by the
  minimum version. Do not use `OLD` policies or suppress warnings to conceal
  obsolete first-party code. Isolate documented upstream compatibility
  problems rather than weakening the whole project.
- Consult the versioned official documentation for command syntax and
  supported generators. Official 4.4 documentation takes precedence over
  older examples in the following required design references:
  - <https://cmake.org/cmake/help/v4.4/>
  - <https://cmake.org/cmake/help/v4.4/release/4.4.html>
  - <https://cliutils.gitlab.io/modern-cmake/>
  - <https://gist.github.com/mbinna/c61dbb39bca0e4fb7d1f73b0d66a4fd1>
  - <https://softwarecraft.ch/most-common-cmake-anti-patterns/>

## Target-based build design

- Model each subsystem as a target with explicit direct dependencies. Build
  the installed library as `flow` and expose it as
  `flow::core`; split components into internal targets instead of
  one monolithic target. Keep the root file a thin orchestrator; put
  subsystem targets near their sources and reusable CMake modules under
  `cmake/`.
- Use `target_sources`, `target_compile_features`, `target_compile_options`,
  `target_compile_definitions`, `target_include_directories`,
  `target_link_options`, and `target_link_libraries`.
- Specify `PRIVATE`, `PUBLIC`, or `INTERFACE` where supported. Default
  implementation details to `PRIVATE`; expose only genuine usage requirements.
  Public headers, include directories, and the C++ standard requirement are
  `PUBLIC`. Do not export project warning flags or warnings-as-errors to
  consumers.
- Attach public headers to the installed target with `FILE_SET HEADERS` and
  `BASE_DIRS include`; install the file set with `GNUInstallDirs`
  destinations. Do not install private headers.
- Request C++23 with `target_compile_features(... cxx_std_23)` using `PUBLIC`
  on targets that expose headers and `PRIVATE` on implementation-only
  targets. Disable compiler extensions on first-party targets with
  `CXX_EXTENSIONS OFF`. Do not inject `-std=` or `/std:` manually.
- Use documented properties for IPO, PIC, visibility, and MSVC runtime
  selection. If a shared library is produced, define an export header and
  hide symbols by default instead of scattering raw visibility flags. Keep
  ABI/runtime settings consistent across linked code through deliberate
  toolchain/project configuration.
- List sources explicitly. Use 4.4 `FILE_SET ... TYPE SOURCES` when
  source-set properties are useful. Do not introduce C++ modules unless
  separately approved.
- Use generator expressions for configuration/language/compiler differences.
  Support single- and multi-config generators; do not assume that
  `CMAKE_BUILD_TYPE` selects the configuration everywhere.

## Presets, dependencies, and portability

- Maintain checked-in configure, build, test, and package/workflow presets.
  Use preset schema **12**, supported by CMake 4.4; the schema number is not
  the CMake version number.
- Use shared hidden presets/inheritance for common settings and separate
  out-of-source binary directories per incompatible configuration/toolchain.
  Keep local machine overrides in ignored `CMakeUserPresets.json`.
- CI and developer instructions must use the same presets. Put compiler,
  SDK, sysroot, and cross-compilation selection in presets/toolchain files,
  before language detection, not in individual subsystem build files.
- Prefer `find_package(... CONFIG REQUIRED)` and imported targets when
  upstream provides a config package. Use official Find modules where
  appropriate; wrap legacy variable-only packages in imported targets.
- Do not vendor everything by default. Approved pinned source dependencies
  remain permitted behind the library's internal implementation boundary.
- Never hard-code personal paths, compiler paths, SDK locations, binary names,
  or generator-specific output layouts. Use imported executable targets,
  `$<TARGET_FILE:...>`, and appropriate current source/binary directories.
- Prefer CMake built-ins and `cmake -E` for portable build operations. Avoid
  shell-specific commands; explicitly discover any required external tools.

## Generated files, packaging, and install

- Generate files in the binary tree. Use `configure_file` for configure-time
  substitution such as the version header, and
  `add_custom_command(OUTPUT ...)` for build-time generation. Declare
  `DEPENDS`, `BYPRODUCTS` where applicable, and `VERBATIM`; make generated
  inputs part of the build graph.
- Keep custom targets as drivers for declared outputs. A no-change rebuild
  must not rerun generation.
- Ship install rules from day one. Install the library target, its
  `FILE_SET HEADERS`, and the export set. Keep build-tree paths out of
  installed interfaces.
- Use `CMakePackageConfigHelpers` to generate `flow-config.cmake` and a
  version file. Expose the package under the `flow::` namespace and
  choose an explicit compatibility policy; prefer the 4.4 `SemanticVersion`
  mode when the public API follows SemVer.
- Keep a consumer test that installs into a temporary prefix and builds a
  minimal external project using only `find_package(flow CONFIG
  REQUIRED)`. Run it for every packaging change.
- Register tests through CTest using `add_test(NAME ... COMMAND ...)` and
  executable targets. Set useful names, labels (`unit`, `integration`,
  `consumer`), timeouts, and resource rules. Test presets must show failures
  and reject unexpectedly empty suites.

## Correctness tests

- Every public behavior needs a unit test; composition across components
  needs an integration test; the installed package needs the consumer test.
- Build examples as part of the normal build so API changes break them
  immediately. Do not install examples.
- Tests must fail loudly. Do not skip, delete, or weaken a test to obtain a
  passing run. Fix first-party defects instead of suppressing sanitizer
  findings.
- Keep benchmarks separate from correctness tests and out of the installed
  package. Report only measurements you actually ran.
- Use 4.4 `cmake_diagnostic()` for diagnostic control; do not introduce
  deprecated `CMAKE_WARN_DEPRECATED`/`CMAKE_ERROR_DEPRECATED` settings or
  `-Wdev` spelling. New scripts should use `-Wauthor` where appropriate.
  Diagnostic control must not hide first-party defects.
- Use 4.4 test discovery, test-build dependencies, and instrumentation only
  when the selected framework/generator and verification task need them.

## Prohibited CMake patterns

- Directory-wide `include_directories`, `link_directories`, `link_libraries`,
  `add_definitions`, `add_compile_options`, `add_compile_definitions`, or
  `add_link_options` for first-party target configuration.
- Mutating `CMAKE_CXX_FLAGS`, `CMAKE_C_FLAGS`, or linker flag strings in
  project code; manually specifying `-I`, `-L`, or library filenames instead
  of consuming targets. Toolchain-specific necessities must be documented.
- `file(GLOB)`/`GLOB_RECURSE` to discover build sources, even with
  `CONFIGURE_DEPENDS`.
- In-source builds, generated files written into source directories,
  `execute_process` used to compile at configure time, or unconditional
  custom targets that rebuild generated artifacts on every invocation.
- Overriding built-in commands such as `find_package` or calling undocumented
  underscore-prefixed replacements. Prefer functions over macros for helpers.
- `CACHE ... FORCE` that overrides user choices, leaking warning policies into
  third-party projects, or using a giant helper framework that obscures
  ordinary target declarations.

## Verification for build-system changes

- Inspect the affected presets and target dependencies before editing.
- Run configure, build, and CTest through the relevant checked-in presets in
  a fresh binary directory; also check incremental and no-change rebuilds.
- Verify Windows/Linux and relevant single-/multi-config configurations.
  Report untested configurations explicitly rather than claiming they pass.
- For install/export changes, install into a temporary prefix and build a
  minimal external consumer using only the installed package. Verify the
  exported target reports the expected include directories, compile features,
  and link dependencies.
- For public API changes, build the examples and consumer test against the
  candidate tree, and confirm the documented behavior matches the tests.
- Record actual commands and outcomes. Do not claim successful configuration
  or compilation when only documentation was edited or no build exists yet.

<!-- BEGIN BEADS CODEX SETUP: generated by bd setup codex -->
## Beads Issue Tracker

Use Beads (`bd`) for durable task tracking in repositories that include it. Use the `beads` skill at `.agents/skills/beads/SKILL.md` (project install) or `~/.agents/skills/beads/SKILL.md` (global install) for Beads workflow guidance, then use the `bd` CLI for issue operations.

### Quick Reference

```bash
bd ready                # Find available work
bd show <id>            # View issue details
bd update <id> --claim  # Claim work
bd close <id>           # Complete work
bd prime                # Refresh Beads context
```

### Rules

- Use `bd` for all task tracking; do not create markdown TODO lists.
- Run `bd prime` when Beads context is missing or stale. Codex 0.129.0+ can load Beads context automatically through native hooks; use `/hooks` to inspect or toggle them.
- Keep persistent project memory in Beads via `bd remember`; do not create ad hoc memory files.

**Architecture in one line:** issues live in a local Dolt DB; sync uses `refs/dolt/data` on your git remote; `.beads/issues.jsonl` is a passive export. See https://github.com/gastownhall/beads/blob/main/docs/core-concepts/sync-concepts.md for details and anti-patterns.
<!-- END BEADS CODEX SETUP -->
