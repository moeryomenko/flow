cmake_minimum_required(VERSION 4.4)
project(Flow VERSION 1.10.0 LANGUAGES CXX)

option(
  FLOW_ENABLE_TRY_SCHEDULE "Build the audited signal scheduling provider"
  OFF
)

option(
  FLOW_ENABLE_COMPILER "Build the optional Clang recipe analyzer"
  OFF
)

option(FLOW_ENABLE_BULK "Install the policy-bearing bulk extension" ON)

option(
  FLOW_ENABLE_TRANSPORT
  "Build the optional authenticated transport provider"
  OFF
)

option(
  FLOW_ENABLE_EXECUTION "Build the first-party execution library"
  OFF
)

option(FLOW_BUILD_BENCHMARKS "Build the private Flow benchmark CLI" OFF)

option(
  FLOW_ENABLE_CLANG_EXECUTION_COMPAT
  "Use the existing Clang/libc++ C++26 execution compatibility profile"
  OFF
)

if(FLOW_ENABLE_CLANG_EXECUTION_COMPAT AND NOT FLOW_ENABLE_EXECUTION)
  message(
    FATAL_ERROR
    "FLOW_ENABLE_CLANG_EXECUTION_COMPAT requires FLOW_ENABLE_EXECUTION=ON."
  )
endif()

set(feature_manifest "${PROJECT_BINARY_DIR}/package/features.json")

if(FLOW_ENABLE_TRY_SCHEDULE)
  # A new configuration must earn its own public capability claim.
  file(REMOVE "${feature_manifest}")
endif()

include(GNUInstallDirs)
include(CTest)
find_package(Threads REQUIRED)

include(cmake/Toolchain.cmake)

add_subdirectory(src/core)
add_subdirectory(src/extensions)
add_subdirectory(src/memory)
add_subdirectory(src/io)

if(FLOW_ENABLE_TRANSPORT)
  add_subdirectory(src/transport)
endif()

add_subdirectory(src/control)

if(TARGET flow-linux-uring)
  add_subdirectory(src/net)
endif()

add_subdirectory(src/graph)
add_subdirectory(src/cpu/admission)
add_subdirectory(src/cpu/workers)

if(TARGET flow-linux-uring AND TARGET flow-kernel-avx2)
  add_subdirectory(src/runtime)
endif()

if(FLOW_ENABLE_EXECUTION)
  add_subdirectory(src/execution)
endif()

if(FLOW_ENABLE_TRY_SCHEDULE)
  add_subdirectory(src/try_schedule)
endif()

if(FLOW_ENABLE_COMPILER)
  # Installed LLVM package checks can use C (for example, FindLibEdit).
  enable_language(C)

  add_subdirectory(tools/compiler)
endif()

include(cmake/Install.cmake)

option(FLOW_BUILD_QUEUE_TESTS "Build bounded_queue protocol tests" OFF)
option(FLOW_BUILD_QUEUE_BENCHMARKS "Build private queue comparison tools" OFF)

if(BUILD_TESTING)
  add_subdirectory(tests)
endif()

if(FLOW_BUILD_QUEUE_TESTS)
  if(NOT BUILD_TESTING)
    message(FATAL_ERROR "FLOW_BUILD_QUEUE_TESTS requires BUILD_TESTING=ON")
  endif()
  add_subdirectory(tests/queue-protocol)
endif()

if(FLOW_BUILD_QUEUE_BENCHMARKS)
  add_subdirectory(benchmarks/queue-protocol)
endif()

if(FLOW_BUILD_BENCHMARKS)
  add_subdirectory(benchmarks)
endif()

if(PROJECT_IS_TOP_LEVEL)
  add_subdirectory(examples)
  set(CPACK_GENERATOR TGZ)
  set(CPACK_PACKAGE_NAME flow)
  set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")

  include(CPack)
endif()
