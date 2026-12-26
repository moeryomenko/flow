function(flow_queue_case target)
  add_executable("${target}" ${ARGN})
  target_link_libraries("${target}" PRIVATE flow::extensions)
  set_target_properties("${target}" PROPERTIES CXX_EXTENSIONS OFF
    CXX_SCAN_FOR_MODULES OFF COMPILE_WARNING_AS_ERROR ON)
  target_compile_options("${target}" PRIVATE
    "$<$<CXX_COMPILER_FRONTEND_VARIANT:GNU>:-Wall;-Wextra;-Wpedantic>"
    "$<$<CXX_COMPILER_FRONTEND_VARIANT:MSVC>:/W4>")
  add_test(NAME "${target}" COMMAND "${target}")
  set_tests_properties("${target}" PROPERTIES LABELS unit TIMEOUT 20)
endfunction()

function(flow_static_case target source_dir)
  flow_queue_case("${target}" "${source_dir}/static-queue.cpp" ${ARGN})
  target_compile_definitions("${target}" PRIVATE TEST_WITHOUT_EXCEPTIONS)
  target_compile_options("${target}" PRIVATE
    "$<$<CXX_COMPILER_FRONTEND_VARIANT:GNU>:-fno-exceptions>"
    "$<$<CXX_COMPILER_FRONTEND_VARIANT:MSVC>:/EHs-;/EHc->")
endfunction()

function(flow_noalloc_case target source_dir)
  flow_static_case("${target}" "${source_dir}"
    "${source_dir}/static-queue-noalloc.cpp" "${source_dir}/erased-allocation.cpp")
endfunction()

function(add_queue_tests prefix source_dir)
  flow_queue_case("${prefix}-queue" "${source_dir}/queue.cpp")
  # The opt-in suite registers both drivers together in tests/queue-protocol.
  # Keep the stock installed-consumer evidence inventory unchanged.
  if(NOT (FLOW_BUILD_QUEUE_TESTS AND prefix STREQUAL "flow"))
    flow_noalloc_case("${prefix}-static-queue" "${source_dir}")
  endif()
endfunction()
