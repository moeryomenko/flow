cmake_minimum_required(VERSION 4.4)
project(Flow VERSION 1.0.0 LANGUAGES CXX)

option(
  SCHED_FLOW_ENABLE_TRY_SCHEDULE "Build the audited signal scheduling provider"
  OFF
)

option(
  SCHED_FLOW_ENABLE_COMPILER "Build the optional Clang recipe analyzer"
  OFF
)

option(SCHED_FLOW_ENABLE_BULK "Install the policy-bearing bulk extension" ON)

option(
  SCHED_FLOW_ENABLE_TRANSPORT
  "Build the optional authenticated transport provider"
  OFF
)

option(
  SCHED_FLOW_ENABLE_EXECUTION "Build the first-party execution library"
  OFF
)

option(SCHED_FLOW_BUILD_BENCHMARKS "Build the private Flow benchmark CLI" OFF)

option(
  SCHED_FLOW_ENABLE_CLANG_EXECUTION_COMPAT
  "Use the existing Clang/libc++ C++26 execution compatibility profile"
  OFF
)

if(SCHED_FLOW_ENABLE_CLANG_EXECUTION_COMPAT AND NOT SCHED_FLOW_ENABLE_EXECUTION)
  message(
    FATAL_ERROR
    "SCHED_FLOW_ENABLE_CLANG_EXECUTION_COMPAT requires SCHED_FLOW_ENABLE_EXECUTION=ON."
  )
endif()

set(feature_manifest "${PROJECT_BINARY_DIR}/package/features.json")

if(SCHED_FLOW_ENABLE_TRY_SCHEDULE)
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

if(SCHED_FLOW_ENABLE_TRANSPORT)
  add_subdirectory(src/transport)
endif()

add_subdirectory(src/control)

if(TARGET flow-linux-uring)
  add_subdirectory(src/net)
endif()

add_subdirectory(src/flow)
add_subdirectory(src/cpu/admission)
add_subdirectory(src/cpu/workers)

if(TARGET flow-linux-uring AND TARGET flow-kernel-avx2)
  add_subdirectory(src/runtime)
endif()

if(SCHED_FLOW_ENABLE_EXECUTION)
  add_subdirectory(src/execution)
endif()

if(SCHED_FLOW_ENABLE_TRY_SCHEDULE)
  add_subdirectory(src/try_schedule)
endif()

if(SCHED_FLOW_ENABLE_COMPILER)
  # Installed LLVM package checks can use C (for example, FindLibEdit).
  enable_language(C)

  add_subdirectory(tools/compiler)
endif()

include(cmake/Install.cmake)

if(BUILD_TESTING)
  add_subdirectory(tests)
endif()

if(SCHED_FLOW_BUILD_BENCHMARKS)
  add_subdirectory(benchmarks)
endif()

if(PROJECT_IS_TOP_LEVEL)
  add_subdirectory(examples)
  set(CPACK_GENERATOR TGZ)
  set(CPACK_PACKAGE_NAME flow)
  set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")

  include(CPack)
endif()
