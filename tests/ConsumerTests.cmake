# Expectations come from the selected producer profile, independently of
# CTest registration in the installed consumer projects.
set(allowed_skip_args)
if(evidence_suite STREQUAL "core")
  set(required_tests consumer.runs consumer-queue consumer-static-queue
    consumer.stop consumer.execution consumer.execution-no-exceptions consumer.domains
    consumer-inline-senders consumer-inline-senders-no-exceptions consumer-pipe
    consumer-scheduling consumer.hosted consumer.hosted-no-exceptions
    consumer-hosted-regressions.stop consumer-hosted-regressions.deadline
    consumer-hosted-regressions-no-exceptions.stop consumer-hosted-regressions-no-exceptions.deadline
    consumer-erased consumer-erased-no-exceptions consumer.erased-domain consumer.fixed-pool
    consumer.cpu consumer.cpu-no-exceptions consumer-sync-wait consumer-sync-wait-no-exceptions
    consumer-child-operations consumer-child-operations-no-exceptions consumer-static-child-operations
    consumer-cleanup consumer-cleanup-no-exceptions consumer-fan consumer-fan-no-exceptions
    consumer-scope consumer-scope-no-exceptions consumer-time consumer-time-no-exceptions consumer.handoff)
  if(expect_bulk)
    list(APPEND required_tests consumer-bulk consumer-bulk-no-exceptions)
  endif()
  if(expect_try_schedule)
    list(APPEND required_tests consumer.try-schedule)
  endif()
elseif(evidence_suite STREQUAL "static")
  set(required_tests static.portable)
  if(expect_runtime)
    foreach(mode IN ITEMS caller owned)
      foreach(phase IN ITEMS unwind capabilities development fixed)
        list(APPEND required_tests "static.runtime-${mode}-${phase}")
      endforeach()
      if(consumer_named_uring)
        list(APPEND required_tests "static.runtime-${mode}-named")
      else()
        list(APPEND allowed_skip_args --allow-skip "static.runtime-${mode}-named"
          "The named Linux 7.3 io_uring profile was not selected")
      endif()
    endforeach()
    foreach(phase IN ITEMS cancel-pressure fixed-cpu-first dispatch-stop-first
        transform-stop-first transform-stop-after task-stop-cpu-first task-stop-both-on-cpu
        task-stop-both-on-io task-stop-callback-success task-stop-callback-stopped
        task-stop-callback-failed)
      list(APPEND required_tests "static.runtime-caller-${phase}")
    endforeach()
    foreach(phase IN ITEMS stale-managed-shutdown stale-managed-requested
        stale-transform-shutdown stale-transform-requested)
      list(APPEND required_tests "static.runtime-owned-${phase}")
    endforeach()
  endif()
elseif(evidence_suite STREQUAL "io")
  set(required_tests consumer.io-hosted consumer.io-no-exceptions)
  if(expect_linux_uring)
    list(APPEND required_tests consumer.linux-files consumer.linux-file-delivery consumer.linux-nic-support)
    if(consumer_named_uring)
      list(APPEND required_tests consumer.linux-files-named consumer.linux-fixed-named
        consumer.linux-clone-named consumer.linux-fixed consumer.linux-clone)
    endif()
  endif()
elseif(evidence_suite STREQUAL "net")
  set(required_tests consumer.net consumer.net-hardware-receive)
  if(consumer_named_uring)
    list(APPEND required_tests consumer.net-named consumer.net-direct-named consumer.net-bundle-named
      consumer.net-direct consumer.net-bundle)
  else()
    foreach(feature IN ITEMS multishot incremental)
      list(APPEND allowed_skip_args --allow-skip "consumer.net-${feature}"
        "Development probe for an optional receive profile")
    endforeach()
  endif()
elseif(evidence_suite STREQUAL "runtime")
  set(required_tests managed-pipe managed-pipe-no-exceptions)
  foreach(phase IN ITEMS caller owned cancel plan-caller plan-owned completion-wake-owned
      completion-timeout-owned completion-vector-owned lease-return-after-join lease-return-during-detach
      shutdown-deadline-caller shutdown-deadline-owned io-progress-caller io-progress-owned scope-drain
      seal-after-task seal-after-read seal-after-vector seal-after-write failure-caller failure-owned
      expired-caller expired-owned parallel-pipe-caller parallel-pipe-owned parallel-bitmap-caller
      parallel-join-owned parallel-failure-owned parallel-cancel-owned parallel-shutdown-owned
      parallel-mixed-owned observation-caller observation-owned prefetch-backlog-caller
      prefetch-backlog-owned prefetch-service-caller prefetch-service-owned prefetch-stale-caller
      prefetch-rates-caller prefetch-rates-owned prefetch-handoff-caller prefetch-handoff-owned
      prefetch-handoff-loss-caller prefetch-handoff-loss-owned telemetry-none telemetry-opt-out)
    list(APPEND required_tests "sched-flow.runtime-${phase}")
  endforeach()
elseif(evidence_suite STREQUAL "runtime-provider")
  set(required_tests sched-flow.runtime-provider-registration sched-flow.runtime-provider-linked
    sched-flow.runtime-provider-module)
elseif(evidence_suite STREQUAL "memory")
  set(required_tests consumer.memory-hosted consumer.memory-no-exceptions)
elseif(evidence_suite STREQUAL "flow")
  set(required_tests consumer.flow-no-exceptions)
elseif(evidence_suite STREQUAL "transport")
  set(required_tests transport-consumer)
elseif(evidence_suite STREQUAL "execution")
  set(required_tests execution.consumer.external execution.consumer.example execution.consumer.parallel
    execution.consumer.parallel-replacement execution.consumer.mixed
    execution.consumer.hosted-pool execution.consumer.memory-resource
    execution.consumer.example-pipe execution.consumer.example-scheduling
    execution.consumer.example-hosted execution.consumer.extensions)
  if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux")
    list(APPEND required_tests execution.consumer.deployment)
  endif()
  if(execution_signal)
    list(APPEND required_tests execution.consumer.signal)
  endif()
  if(expect_runtime)
    list(APPEND required_tests execution.consumer.resources)
    if(consumer_named_uring)
      list(APPEND required_tests execution.consumer.example-managed)
    else()
      list(APPEND allowed_skip_args --allow-skip execution.consumer.example-managed
        "The named Linux 7.3 io_uring profile was not selected")
    endif()
  endif()
else()
  message(FATAL_ERROR "Unknown installed consumer evidence suite: ${evidence_suite}")
endif()
