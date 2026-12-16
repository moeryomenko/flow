cmake_minimum_required(VERSION 4.4)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  project(SchedFlowRuntimeConsumer LANGUAGES CXX)
  enable_testing()
  if(producer_libdir)
    find_package(sched-flow CONFIG REQUIRED COMPONENTS runtime
      PATHS "${CMAKE_PREFIX_PATH}"
      PATH_SUFFIXES "${producer_libdir}/cmake/sched-flow"
      NO_DEFAULT_PATH
    )
  else()
    find_package(sched-flow CONFIG REQUIRED COMPONENTS runtime)
  endif()
  foreach(target IN ITEMS managed-pipe managed-pipe-no-exceptions)
    add_executable("${target}" managed.cpp)
    target_link_libraries("${target}" PRIVATE sched_flow::runtime)
    set_target_properties("${target}" PROPERTIES CXX_EXTENSIONS OFF CXX_SCAN_FOR_MODULES OFF)
    add_test(NAME "${target}" COMMAND "${target}")
    set_tests_properties("${target}" PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 20)
  endforeach()
  target_compile_options(managed-pipe-no-exceptions PRIVATE -fno-exceptions)
  file(READ "${sched-flow_TOOLCHAIN_MANIFEST}" toolchain)
  string(JSON SCHED_FLOW_STANDARD_LIBRARY GET "${toolchain}" standard_library)
endif()

add_executable(sched-flow-runtime-flight-test flight.cpp)
target_link_libraries(sched-flow-runtime-flight-test PRIVATE sched_flow::runtime)
if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/managed_lifecycle_probe.hpp")
  target_include_directories(sched-flow-runtime-flight-test PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../../../src/runtime")
endif()
set_target_properties(sched-flow-runtime-flight-test PROPERTIES
  CXX_EXTENSIONS OFF CXX_SCAN_FOR_MODULES OFF COMPILE_WARNING_AS_ERROR ON)
target_compile_options(sched-flow-runtime-flight-test PRIVATE
  -Wall -Wextra -Wpedantic -fno-exceptions)
if(SCHED_FLOW_STANDARD_LIBRARY STREQUAL "libc++")
  set(affine_avx2_symbol _ZN10sched_flow3cpu7kernels11affine_avx2ENSt3__14spanIKSt4byteLm18446744073709551615EEENS3_IS4_Lm18446744073709551615EEENS0_16dispatch_optionsENS0_10store_modeE)
  set(steady_now_symbol _ZNSt3__16chrono12steady_clock3nowEv)
  set(probe_avx2_symbol _ZN10sched_flow3cpu7kernels10probe_avx2ENSt3__14spanIKSt4byteLm18446744073709551615EEERNS0_6detail11kernel_work11probe_stateEhb)
else()
  set(affine_avx2_symbol _ZN10sched_flow3cpu7kernels11affine_avx2ESt4spanIKSt4byteLm18446744073709551615EES2_IS3_Lm18446744073709551615EENS0_16dispatch_optionsENS0_10store_modeE)
  set(steady_now_symbol _ZNSt6chrono3_V212steady_clock3nowEv)
  set(probe_avx2_symbol _ZN10sched_flow3cpu7kernels10probe_avx2ESt4spanIKSt4byteLm18446744073709551615EERNS0_6detail11kernel_work11probe_stateEhb)
endif()
foreach(wrapper IN ITEMS affine_avx2 steady_now probe_avx2)
  string(TOUPPER "${wrapper}" macro)
  target_compile_definitions(sched-flow-runtime-flight-test PRIVATE
    "${macro}_SYMBOL=\"${${wrapper}_symbol}\"")
  target_link_options(sched-flow-runtime-flight-test PRIVATE
    "LINKER:--wrap=${${wrapper}_symbol}")
endforeach()
target_link_options(sched-flow-runtime-flight-test PRIVATE
  "LINKER:--wrap=malloc" "LINKER:--wrap=calloc" "LINKER:--wrap=realloc"
  "LINKER:--wrap=_Znwm" "LINKER:--wrap=_Znam"
  "LINKER:--wrap=_ZnwmSt11align_val_t" "LINKER:--wrap=_ZnamSt11align_val_t"
  "LINKER:--wrap=pthread_create" "LINKER:--wrap=pthread_join"
  "LINKER:--wrap=pthread_mutex_trylock"
  "LINKER:--wrap=nanosleep"
  "LINKER:--wrap=io_uring_get_events"
  "LINKER:--wrap=io_uring_peek_batch_cqe"
  "LINKER:--wrap=io_uring_wait_cqe_timeout"
  "LINKER:--wrap=_ZN10sched_flow14runtime_detail5state7wake_ioEv"
  "LINKER:--wrap=_ZNK10sched_flow14runtime_detail16flow_observation7deliverEv"
)
foreach(scenario IN ITEMS caller owned cancel plan-caller plan-owned
                          completion-wake-owned completion-timeout-owned
                          completion-vector-owned
                          lease-return-after-join lease-return-during-detach
                          shutdown-deadline-caller shutdown-deadline-owned
                          io-progress-caller io-progress-owned scope-drain
                          seal-after-task seal-after-read seal-after-vector seal-after-write
                          failure-caller failure-owned expired-caller expired-owned
                          parallel-pipe-caller parallel-pipe-owned
                          parallel-bitmap-caller parallel-join-owned parallel-failure-owned
                          parallel-cancel-owned parallel-shutdown-owned parallel-mixed-owned
                          observation-caller observation-owned
                          prefetch-backlog-caller prefetch-backlog-owned
                          prefetch-service-caller prefetch-service-owned
                          prefetch-stale-caller prefetch-rates-caller
                          prefetch-rates-owned
                          prefetch-handoff-caller prefetch-handoff-owned
                          prefetch-handoff-loss-caller prefetch-handoff-loss-owned)
  add_test(NAME "sched-flow.runtime-${scenario}"
    COMMAND sched-flow-runtime-flight-test "${scenario}")
  set_tests_properties("sched-flow.runtime-${scenario}" PROPERTIES
    LABELS integration TIMEOUT 20 SKIP_RETURN_CODE 77)
endforeach()

foreach(scenario IN ITEMS telemetry-none telemetry-opt-out)
  add_test(NAME "sched-flow.runtime-${scenario}"
    COMMAND sched-flow-runtime-flight-test "${scenario}")
  set_tests_properties("sched-flow.runtime-${scenario}" PROPERTIES
    LABELS integration TIMEOUT 20)
endforeach()
