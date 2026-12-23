set(generated_include_dir "${PROJECT_BINARY_DIR}/include")
configure_file(
  "${PROJECT_SOURCE_DIR}/cmake/version.hpp.in"
  "${generated_include_dir}/flow/version.hpp"
  @ONLY
)

add_library(flow INTERFACE)
add_library(flow::core ALIAS flow)
set_target_properties(flow PROPERTIES EXPORT_NAME core)
target_compile_features(flow INTERFACE cxx_std_23)
target_link_libraries(flow INTERFACE Threads::Threads)
target_sources(flow
  INTERFACE
    FILE_SET HEADERS
    BASE_DIRS "${generated_include_dir}" "${PROJECT_SOURCE_DIR}/include"
    FILES
      "${generated_include_dir}/flow/version.hpp"
      "${PROJECT_SOURCE_DIR}/include/flow/detail/inline-senders.hpp"
      "${PROJECT_SOURCE_DIR}/include/flow/detail/normalization.hpp"
      "${PROJECT_SOURCE_DIR}/include/flow/detail/dependent-operations.hpp"
      "${PROJECT_SOURCE_DIR}/include/flow/detail/execution-transitions.hpp"
      "${PROJECT_SOURCE_DIR}/include/flow/detail/fan-in.hpp"
      "${PROJECT_SOURCE_DIR}/include/flow/detail/hosted-work.hpp"
      "${PROJECT_SOURCE_DIR}/include/flow/detail/split.hpp"
      "${PROJECT_SOURCE_DIR}/include/flow/detail/static-operation-storage.hpp"
      "${PROJECT_SOURCE_DIR}/include/flow/detail/native-execution.hpp"
      "${PROJECT_SOURCE_DIR}/include/flow/static-connect.hpp"
      "${PROJECT_SOURCE_DIR}/include/flow/ext/erased.hpp"
      "${PROJECT_SOURCE_DIR}/include/flow/hosted.hpp"
      "${PROJECT_SOURCE_DIR}/include/flow/stop_token.hpp"
      "${PROJECT_SOURCE_DIR}/include/flow/detail/native-wait.hpp"
)
