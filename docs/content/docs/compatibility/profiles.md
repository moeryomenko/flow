+++
title = "Execution profiles"
description = "Match C++ language mode, signature discovery and the runtime registry."
weight = 20
+++

Set `FLOW_ENABLE_EXECUTION=ON` and choose `FLOW_EXECUTION_PROFILE` when configuring the **producer**. With the standard GCC or Clang preset, `portable` is the default.

| Profile | Consumer mode | How discovery works |
| --- | --- | --- |
| `portable` | C++23 or C++26 | Typed results distinguish dependent and unavailable signatures |
| `strict` | C++26 | Uses constant-evaluated exceptions, structured binding packs and pack indexing |
| `clang-compat` | C++26 with Clang and libc++ | Uses typed discovery and C++26 packs |

The portable and strict profiles have different discovery rules. For
Clang with libc++, follow the [configure recipe](https://github.com/moeryomenko/flow/blob/main/docs/api/execution-v2.md#clang-231-with-libc).
The historical `FLOW_ENABLE_CLANG_EXECUTION_COMPAT` switch selects a
default that an explicit profile overrides.

Select C++26 explicitly for both C++26 profiles. For example, add `target_compile_features(app PRIVATE cxx_std_26)` to the consumer. Compiling a consumer in C++26 mode alone leaves a portable installation on its original profile. To change profiles, use a fresh build and install prefix, then rebuild all consumers.

## Check the compiler

Execution needs runtime exceptions, RTTI, `__builtin_structured_binding_size` and the constant-evaluation features checked during configuration. The project verified GCC 16.2.1 and Clang 23.1.7. For other versions, check the actual probe output. Linux also requires linker support for `-z nodelete`. See the [Clang with libc++ recipe](https://github.com/moeryomenko/flow/blob/main/docs/api/execution-v2.md#clang-231-with-libc).

## Ship the shared registry

Even an inline-only consumer links `flow::execution`. The static execution archive depends on a shared profile registry. Ship the matching versioned library and SONAME link. With a Linux installation laid out as below, set each binary's own RUNPATH relative to its directory.

| Installed object | Registry location | Example RUNPATH |
| --- | --- | --- |
| `bin/app` | `lib/` | `$ORIGIN/../lib` |
| `lib/plugins/worker.so` | `lib/` | `$ORIGIN/..` |

The first registration selects a profile for that loaded registry instance. A conflicting plugin can abort the process. A matching profile alone cannot guarantee ABI compatibility across compilers, standard libraries or header revisions.

{% <devlab.callout type="warning" title="Before unloading a plugin"> %}
Join its threads and destroy callbacks, operations and other references into its code. Retaining the registry does not keep the plugin loaded.
{% </devlab.callout> %}

Read the [profile lifetime contract](https://github.com/moeryomenko/flow/blob/main/docs/api/execution-v2.md#profile-selection-and-plugin-lifetime) before designing a plugin boundary.

## What the profiles cover

See [coverage and deviations](@/docs/compatibility/coverage.md) for the recorded toolchain matrix and open questions.

Flow tracks WG21 N5050 with partial coverage. The installed `execution` manifest entry reports `language_profile`, `signature_discovery` and `profile_registry`. Sender types and customization points belong to Flow. Check the [clause inventory](https://github.com/moeryomenko/flow/blob/main/docs/api/execution-v2-inventory.md) for test IDs and deviations, including [remaining native dependencies](https://github.com/moeryomenko/flow/blob/main/docs/api/execution-v2-inventory.md#remaining-native-dependencies). The [domain transformation draft](https://github.com/moeryomenko/flow/blob/main/docs/api/n5050-domain-transform-wording.md) discusses an open wording question.

[STATIC](https://github.com/moeryomenko/flow/blob/main/docs/api/static.md) describes separately documented operations using caller storage with exceptions disabled. It applies only to the facilities listed in the installed manifest and leaves the execution build's exception requirement intact.
