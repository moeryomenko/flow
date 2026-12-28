add_executable(flow-pipeline-example "${CMAKE_CURRENT_LIST_DIR}/flow_pipeline.cpp")
target_link_libraries(flow-pipeline-example PRIVATE
  flow::execution flow::extensions flow::execution_hosted)
set_target_properties(flow-pipeline-example PROPERTIES
  CXX_EXTENSIONS OFF CXX_SCAN_FOR_MODULES OFF)
if(NOT FLOW_EXECUTION_PROFILE STREQUAL "portable")
  set_target_properties(flow-pipeline-example PROPERTIES
    CXX_STANDARD 26 CXX_STANDARD_REQUIRED ON)
endif()
if(BUILD_TESTING OR CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  add_test(NAME flow-pipeline-example COMMAND flow-pipeline-example)
  set_tests_properties(flow-pipeline-example PROPERTIES LABELS integration TIMEOUT 30)
endif()
