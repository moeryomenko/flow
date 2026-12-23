add_library(flow-cpu-admission OBJECT ledger.cpp ../grants/grants.cpp)
set_target_properties(flow-cpu-admission PROPERTIES
  CXX_EXTENSIONS OFF
  CXX_SCAN_FOR_MODULES OFF
  COMPILE_WARNING_AS_ERROR ON
  POSITION_INDEPENDENT_CODE ON
)
target_compile_features(flow-cpu-admission PUBLIC cxx_std_23)
target_include_directories(flow-cpu-admission PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}"
)
target_link_libraries(flow-cpu-admission PUBLIC flow-operation-control)
target_compile_options(flow-cpu-admission PRIVATE
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:GNU>:-Wall;-Wextra;-Wpedantic;-fno-exceptions>"
  "$<$<CXX_COMPILER_FRONTEND_VARIANT:MSVC>:/W4;/EHs-;/EHc->"
)
