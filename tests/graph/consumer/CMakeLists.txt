cmake_minimum_required(VERSION 4.4)
project(flow-frontier-consumer LANGUAGES CXX)

find_package(flow CONFIG REQUIRED COMPONENTS graph
  PATHS "${CMAKE_PREFIX_PATH}"
  PATH_SUFFIXES "${producer_libdir}/cmake/flow"
  NO_DEFAULT_PATH
)

find_package(flow CONFIG REQUIRED OPTIONAL_COMPONENTS flow)
string(CONCAT retired_target "flow::" "flow")
string(CONCAT retired_component "flow_" "flow_FOUND")
if(${retired_component} OR TARGET "${retired_target}")
  message(FATAL_ERROR "Unexpected retired graph component")
endif()
file(GLOB_RECURSE installed_files RELATIVE "${CMAKE_PREFIX_PATH}" "${CMAKE_PREFIX_PATH}/*")
string(CONCAT retired_header "flow/" "flow[.]hpp")
string(CONCAT retired_archive "flow-" "flow")
foreach(path IN LISTS installed_files)
  string(TOLOWER "${path}" lower_path)
  if(lower_path MATCHES "(^|/)${retired_header}$|(^|/)(lib)?${retired_archive}[.]|sched[-_]flow")
    message(FATAL_ERROR "Unexpected retired file: ${path}")
  endif()
endforeach()

get_target_property(features flow::graph INTERFACE_COMPILE_FEATURES)
get_target_property(options flow::graph INTERFACE_COMPILE_OPTIONS)
get_target_property(libraries flow::graph INTERFACE_LINK_LIBRARIES)
get_target_property(headers flow::graph HEADER_DIRS)
cmake_path(IS_PREFIX CMAKE_PREFIX_PATH "${headers}" NORMALIZE relocated_headers)
if(NOT "cxx_std_23" IN_LIST features OR options OR
   NOT libraries STREQUAL "flow::memory" OR NOT relocated_headers)
  message(FATAL_ERROR "Unexpected installed flow usage requirements")
endif()

file(READ "${flow_FEATURE_MANIFEST}" manifest)
string(JSON caller_backed GET "${manifest}" partial_modules FLOW caller_backed)
string(JSON exceptions GET "${manifest}" partial_modules FLOW exceptions)
string(JSON profiles LENGTH "${manifest}" enabled_profiles)
string(JSON modules GET "${manifest}" enabled_modules)
string(JSON facility GET "${manifest}" partial_modules FLOW facilities 0)
if(TARGET flow::try_schedule)
  math(EXPR profiles "${profiles} - 1")
endif()
if(NOT caller_backed OR exceptions OR NOT profiles EQUAL 1 OR NOT modules MATCHES "\"stop\"" OR
   NOT facility STREQUAL "lease_bound_dag")
  message(FATAL_ERROR "Unexpected flow feature manifest")
endif()

enable_testing()
add_executable(flow-consumer main.cpp)
target_link_libraries(flow-consumer PRIVATE flow::graph)
set_target_properties(flow-consumer PROPERTIES CXX_EXTENSIONS OFF CXX_SCAN_FOR_MODULES OFF)
target_compile_options(flow-consumer PRIVATE
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:GNU>:-fno-exceptions>"
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:MSVC>:/EHs-;/EHc->"
)
add_test(NAME consumer.graph-no-exceptions COMMAND flow-consumer)
