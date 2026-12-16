string(JSON public_headers GET "${features}" public_headers)
string(JSON wait_facilities GET "${features}" partial_modules WAIT facilities)
manifest_list(wait_without_exceptions partial_modules WAIT exceptions_disabled_forms)
if(public_headers MATCHES "\"sched-flow/sync_wait.hpp\"" OR
   public_headers MATCHES "\"sched-flow/detail/native-wait.hpp\"" OR
   NOT wait_facilities MATCHES "\"sync_wait_with_variant\"" OR
   NOT "error_free_nothrow_wait" IN_LIST wait_without_exceptions)
  message(FATAL_ERROR "Unexpected installed WAIT manifest")
endif()

foreach(target IN ITEMS consumer-sync-wait consumer-sync-wait-no-exceptions)
  add_executable("${target}" sync-wait.cpp)
  set_target_properties("${target}" PROPERTIES
    CXX_EXTENSIONS OFF CXX_SCAN_FOR_MODULES OFF COMPILE_WARNING_AS_ERROR ON)
  target_link_libraries("${target}" PRIVATE sched_flow::core)
  target_compile_options("${target}" PRIVATE
    "$<$<CXX_COMPILER_FRONTEND_VARIANT:GNU>:-Wall;-Wextra;-Wpedantic>"
    "$<$<CXX_COMPILER_FRONTEND_VARIANT:MSVC>:/W4>"
  )
  add_test(NAME "${target}" COMMAND "${target}")
  set_tests_properties("${target}" PROPERTIES TIMEOUT 10)
endforeach()
target_compile_definitions(consumer-sync-wait-no-exceptions PRIVATE TEST_WITHOUT_EXCEPTIONS)
target_compile_options(consumer-sync-wait-no-exceptions PRIVATE
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:GNU>:-fno-exceptions>"
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:MSVC>:/EHs-;/EHc->"
)
