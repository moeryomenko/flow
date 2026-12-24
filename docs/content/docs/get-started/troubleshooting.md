+++
title = "Troubleshooting"
description = "Diagnose a missing component, a failed compiler probe or a runtime startup error."
weight = 40
+++

## CMake cannot find Flow

Set `CMAKE_PREFIX_PATH` to the installation prefix. When using a custom library directory, set `flow_DIR` to the directory containing `flow-config.cmake`. A moved installation needs a fresh consumer build directory.

From the root of the [quickstart](@/docs/get-started/quickstart.md) checkout, run this command to locate the file.

```sh
find build/quickstart-prefix -name flow-config.cmake -print
```

## The execution component is missing

Inspect the [installed manifests](@/docs/get-started/components.md). If `execution.enabled` is false, rebuild Flow with `-DFLOW_ENABLE_EXECUTION=ON` and install to a fresh prefix. Configure a new consumer build against that prefix. Setting this option in a consumer cannot add a missing component to an existing installation.

## The compiler probe fails

Check the compiler and standard library selected in `CMakeCache.txt`. Inspect the failed test in `CMakeFiles/CMakeConfigureLog.yaml`. A working C++23 compiler can still lack `__builtin_structured_binding_size`. Check the [profile requirements](@/docs/compatibility/profiles.md) before changing flags.

## The loader cannot find the registry

For the Linux quickstart, inspect the executable's dependencies and lookup path.

```sh
readelf -d build/demo/demo | grep -E 'NEEDED|RUNPATH|RPATH'
find build/quickstart-prefix -name '*profile-registry*' -print
```

Ship the versioned registry and its SONAME link. Check each plugin's own [RUNPATH](@/docs/compatibility/profiles.md). If the process reports `Flow execution profiles are incompatible`, rebuild the application and all plugins against one installation.

## The kernel rejects io_uring

Check that pkg-config finds the same liburing version used for the provider.

```sh
pkg-config --modversion liburing
```

Record the native startup error. For `EPERM` or `EACCES`, check the service or container policy with the operator. For an unsupported feature, compare the kernel's available ring operations with the [provider startup requirements](https://github.com/moeryomenko/flow/blob/main/docs/api/files.md#starting-and-driving-the-provider). A package can supply the native target while the running kernel still rejects its use.

{% <devlab.callout type="info" title="Reading the managed example result"> %}
Exit code 77 means the example skipped native execution. Record the reason and rerun it on a supported host before declaring the managed path verified.
{% </devlab.callout> %}
