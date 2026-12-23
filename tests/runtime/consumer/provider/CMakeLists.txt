cmake_minimum_required(VERSION 4.4)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  project(FlowProviderConsumer LANGUAGES C CXX)
  enable_testing()
  if(producer_libdir)
    find_package(flow CONFIG REQUIRED COMPONENTS runtime
      PATHS "${CMAKE_PREFIX_PATH}"
      PATH_SUFFIXES "${producer_libdir}/cmake/flow"
      NO_DEFAULT_PATH)
  else()
    find_package(flow CONFIG REQUIRED COMPONENTS runtime)
  endif()
else()
  enable_language(C)
endif()

add_library(flow-provider-fixture MODULE module.cpp)
target_include_directories(flow-provider-fixture PRIVATE
  "$<TARGET_PROPERTY:flow::runtime,INTERFACE_INCLUDE_DIRECTORIES>")
target_compile_features(flow-provider-fixture PRIVATE cxx_std_23)

add_executable(flow-runtime-provider-linked-test provider.cpp linked.c)
target_link_libraries(flow-runtime-provider-linked-test PRIVATE flow::runtime)
target_compile_features(flow-runtime-provider-linked-test PRIVATE c_std_17)

add_executable(flow-runtime-provider-module-test module-host.cpp)
target_link_libraries(flow-runtime-provider-module-test PRIVATE
  flow::runtime ${CMAKE_DL_LIBS})
add_dependencies(flow-runtime-provider-module-test flow-provider-fixture)

foreach(target IN ITEMS flow-provider-fixture
    flow-runtime-provider-linked-test flow-runtime-provider-module-test)
  set_target_properties("${target}" PROPERTIES CXX_EXTENSIONS OFF
    CXX_SCAN_FOR_MODULES OFF C_EXTENSIONS OFF COMPILE_WARNING_AS_ERROR ON)
  target_compile_options("${target}" PRIVATE -Wall -Wextra -Wpedantic
    "$<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions>")
endforeach()

add_test(NAME flow.runtime-provider-registration
  COMMAND flow-runtime-provider-linked-test registration)
add_test(NAME flow.runtime-provider-linked
  COMMAND flow-runtime-provider-linked-test linked)
add_test(NAME flow.runtime-provider-module
  COMMAND flow-runtime-provider-module-test "$<TARGET_FILE:flow-provider-fixture>")
set_tests_properties(flow.runtime-provider-registration
  flow.runtime-provider-linked flow.runtime-provider-module
  PROPERTIES LABELS "integration;provider" TIMEOUT 20)
