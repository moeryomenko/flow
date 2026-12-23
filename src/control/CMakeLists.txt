add_library(flow-operation-control INTERFACE)
target_compile_features(flow-operation-control INTERFACE cxx_std_23)
target_link_libraries(flow-operation-control INTERFACE flow::core)
target_include_directories(flow-operation-control INTERFACE
  "${CMAKE_CURRENT_SOURCE_DIR}"
)
