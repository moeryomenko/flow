+++
title = "Flow"
description = "Compose work in C++23 with senders and receivers. Choose where each step runs and how results, errors and cancellation reach the caller."

[extra.devlab.home]
layout = "wide"
blocks = [
  { type = "hero", eyebrow = "C++ scheduling library", image = "/pipeline.svg", image_alt = "Two loops produce 20 and 22. when_all joins both results, then adds them to get 42.", actions = [
    { label = "Quickstart", path = "@/docs/get-started/quickstart.md" },
    { label = "API reference", path = "@/docs/api/_index.md" }
  ] },
  { type = "features", items = [
    { kicker = "Execution", title = "Join two operations", description = "Run work on separate loops and choose where the results are combined.", path = "@/docs/guides/scheduling.md" },
    { kicker = "Memory", title = "Reuse a buffer", description = "Check when a scratch allocation can be reclaimed and which marks are still valid.", path = "@/docs/guides/memory.md" },
    { kicker = "Runtime", title = "Submit a graph", description = "Follow a managed flow from admission through failure, drain and shutdown.", path = "@/docs/guides/managed.md" }
  ] },
  { type = "learn", title = "Working with Flow", description = "Explore eight examples or look up the contract behind a specific operation.", items = [
    { title = "All examples", description = "Build and run each program.", path = "@/docs/guides/_index.md" },
    { title = "CMake components", description = "Find a header and its target.", path = "@/docs/get-started/components.md" },
    { title = "Migration", description = "Update an existing Sched-Flow project.", path = "@/docs/compatibility/migration.md" },
    { title = "Development", description = "Test, format and profile a change.", path = "@/docs/development/_index.md" }
  ] }
]
+++
