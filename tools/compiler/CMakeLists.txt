if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR CMAKE_CROSSCOMPILING OR NOT CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|amd64|AMD64)$" OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
  message(
    FATAL_ERROR "The optional Clang analyzer supports native Linux x86-64."
  )
endif()
if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang" OR NOT CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "GNU")
  message(FATAL_ERROR "Build the optional analyzer with Clang C++.")
endif()
if(NOT IS_DIRECTORY "${Clang_DIR}")
  message(
    FATAL_ERROR "Set Clang_DIR to an installed Clang CMake package directory."
  )
endif()
find_package(Clang REQUIRED CONFIG PATHS "${Clang_DIR}" NO_DEFAULT_PATH)
set(SCHED_FLOW_CLANG_LIBRARY_VERSION "${LLVM_PACKAGE_VERSION}" PARENT_SCOPE)

add_executable(flow-compiler analysis.cpp main.cpp)
target_link_libraries(flow-compiler PRIVATE clang-cpp LLVM flow::core)
target_include_directories(flow-compiler SYSTEM PRIVATE ${CLANG_INCLUDE_DIRS})
target_include_directories(
  flow-compiler
  PRIVATE "${PROJECT_SOURCE_DIR}/src/cpu/kernels"
)
set_target_properties(
  flow-compiler
  PROPERTIES
  CXX_EXTENSIONS
  OFF
  CXX_SCAN_FOR_MODULES
  OFF
  COMPILE_WARNING_AS_ERROR
  ON
)
target_compile_options(flow-compiler PRIVATE -Wall -Wextra -Wpedantic)

# The formatting driver needs both generated recipe contexts. Declare their
# outputs so incremental and no-change builds follow the actual dependencies.
set(format_recipe_outputs)
foreach(format_recipe IN ITEMS recipe ranges)
  set(
    format_recipe_source
    "${PROJECT_SOURCE_DIR}/tests/compiler/consumer/${format_recipe}.cpp"
  )
  set(format_recipe_dir "${PROJECT_BINARY_DIR}/format-recipes/${format_recipe}")
  set(format_recipe_manifest "${format_recipe_dir}/manifest.json")
  set(format_recipe_header "${format_recipe_dir}/plan.hpp")
  add_custom_command(
    OUTPUT "${format_recipe_manifest}" "${format_recipe_header}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${format_recipe_dir}"
    COMMAND
    flow-compiler
    generate
    "${format_recipe_source}"
    "${PROJECT_BINARY_DIR}/package/features-selected.json"
    "${format_recipe_dir}"
    DEPENDS
    flow-compiler
    "${format_recipe_source}"
    "${PROJECT_BINARY_DIR}/package/features-selected.json"
    VERBATIM
  )
  list(
    APPEND
    format_recipe_outputs
    "${format_recipe_manifest}"
    "${format_recipe_header}"
  )
endforeach()
add_custom_target(flow-format-recipes DEPENDS ${format_recipe_outputs})
