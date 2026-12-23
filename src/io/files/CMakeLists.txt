target_sources(flow-linux-uring
  PRIVATE file.cpp file_context.cpp file_provider.hpp
  PUBLIC
    FILE_SET HEADERS
    BASE_DIRS "${PROJECT_SOURCE_DIR}/include"
    FILES "${PROJECT_SOURCE_DIR}/include/flow/files.hpp"
          "${PROJECT_SOURCE_DIR}/include/flow/linux_uring.hpp"
)
