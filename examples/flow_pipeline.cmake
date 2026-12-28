foreach(example IN ITEMS pipeline sequence)
  add_executable(flow-${example}-example "${CMAKE_CURRENT_LIST_DIR}/flow_${example}.cpp")
  target_link_libraries(flow-${example}-example PRIVATE
    flow::execution flow::extensions flow::execution_hosted)
  if(example STREQUAL "sequence")
    target_link_libraries(flow-sequence-example PRIVATE flow::memory)
  endif()
  set_target_properties(flow-${example}-example PROPERTIES
    CXX_EXTENSIONS OFF CXX_SCAN_FOR_MODULES OFF)
  if(NOT FLOW_EXECUTION_PROFILE STREQUAL "portable")
    set_target_properties(flow-${example}-example PROPERTIES
      CXX_STANDARD 26 CXX_STANDARD_REQUIRED ON)
  endif()
  if(BUILD_TESTING OR CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    add_test(NAME flow-${example}-example COMMAND flow-${example}-example)
    set_tests_properties(flow-${example}-example PROPERTIES LABELS integration TIMEOUT 30)
  endif()
endforeach()
