cmake_minimum_required(VERSION 4.4)
project(FlowDomainExpressions LANGUAGES CXX)
enable_testing()
find_package(Python3 REQUIRED COMPONENTS Interpreter)
find_package(flow CONFIG REQUIRED COMPONENTS execution
  PATHS "${CMAKE_PREFIX_PATH}" NO_DEFAULT_PATH)
find_path(BOOST_UT_INCLUDE_DIR boost/ut.hpp HINTS "$ENV{FLOW_UT_INCLUDE}" REQUIRED)
file(READ "${flow_FEATURE_MANIFEST}" manifest)
string(JSON profile GET "${manifest}" execution language_profile)
if(NOT profile STREQUAL FLOW_EXECUTION_PROFILE)
  message(FATAL_ERROR "Unexpected installed execution profile: ${profile}")
endif()

# The bounded archive experiment is a test control only. Its generated
# header must never enter the public consumer's include path.
set(oracle "${CMAKE_CURRENT_BINARY_DIR}/oracles/literal-expressions.inc")
set(helper "${CMAKE_CURRENT_BINARY_DIR}/control/flow/detail/execution/nested-transform-expression.hpp")
function(domain_fixture name script output)
  set(generator "${CMAKE_CURRENT_SOURCE_DIR}/tools/${script}.py")
  add_custom_command(OUTPUT "${output}"
    COMMAND Python3::Interpreter "${generator}" "${output}"
    DEPENDS "${generator}" VERBATIM)
  add_test(NAME "${name}-is-current"
    COMMAND Python3::Interpreter "${generator}" "${output}" --check)
endfunction()
domain_fixture(literal-oracle generate_literal_tests "${oracle}")
domain_fixture(generated-helper generate_nested_expression "${helper}")

add_executable(expression-helper tests/engine.cpp "${helper}")
target_include_directories(expression-helper PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/control")
add_executable(literal-capacity tests/literal-capacity.cpp)
add_executable(public-domains tests/public-domains.cpp)
target_link_libraries(public-domains PRIVATE flow::execution)

add_executable(public-calls35 tests/public-calls35.cpp)
target_link_libraries(public-calls35 PRIVATE flow::execution)

foreach(target IN ITEMS expression-helper literal-capacity public-domains)
  target_sources("${target}" PRIVATE "${oracle}")
  target_include_directories("${target}" PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/oracles")
  target_include_directories("${target}" SYSTEM PRIVATE "${BOOST_UT_INCLUDE_DIR}")
endforeach()

foreach(target IN ITEMS expression-helper literal-capacity public-domains public-calls35)
  set_target_properties("${target}" PROPERTIES CXX_EXTENSIONS OFF CXX_SCAN_FOR_MODULES OFF)
  target_compile_options("${target}" PRIVATE
    "$<$<CXX_COMPILER_ID:Clang,GNU>:-Wall;-Wextra;-Wpedantic>")
endforeach()
add_test(NAME literal-capacity COMMAND literal-capacity)
add_test(NAME helper-expression COMMAND expression-helper)
add_test(NAME public-domain-expression COMMAND public-domains)
add_test(NAME public-long-chain-calls33 COMMAND public-domains --long-chain=30)
add_test(NAME public-long-chain-calls35 COMMAND public-calls35)
add_test(NAME public-long-chain-calls36 COMMAND public-domains --long-chain=33)
add_test(NAME public-long-chain-calls67 COMMAND public-domains --long-chain=64)
add_test(NAME public-long-unwind-calls36 COMMAND public-domains --long-unwind=33)
set_tests_properties(literal-capacity helper-expression PROPERTIES TIMEOUT 60 LABELS oracle)
set_tests_properties(public-domain-expression public-long-chain-calls33
  public-long-chain-calls35 public-long-chain-calls36 public-long-chain-calls67 public-long-unwind-calls36
  PROPERTIES TIMEOUT 120 LABELS public)

# Probe both sides of the nested expression budget. The oracle is a literal
# call tree, including a surrounding noexcept expression. Only this test
# needs additional Clang parser depth for the largest expressions.
foreach(length IN ITEMS 254 255 256 257 258)
  math(EXPR calls "${length} - 1")
  string(REPEAT "start_domain().transform_sender(ex::start_t(), " ${calls} prefix)
  string(REPEAT ", e)" ${calls} suffix)
  set(source "${CMAKE_CURRENT_BINARY_DIR}/oracles/domain-${length}.cpp")
  configure_file(../contracts/p0-domain.cpp.in "${source}" @ONLY)

  set(target "public-long-chain-calls${length}")
  add_executable("${target}" "${source}")
  target_link_libraries("${target}" PRIVATE flow::execution)
  target_include_directories("${target}" SYSTEM PRIVATE "${BOOST_UT_INCLUDE_DIR}")
  set_target_properties("${target}" PROPERTIES CXX_EXTENSIONS OFF CXX_SCAN_FOR_MODULES OFF)
  target_compile_options("${target}" PRIVATE
    "$<$<CXX_COMPILER_ID:Clang,GNU>:-Wall;-Wextra;-Wpedantic>"
    "$<$<CXX_COMPILER_ID:Clang>:-fbracket-depth=512>")

  add_test(NAME "${target}" COMMAND "${target}")
  set_tests_properties("${target}" PROPERTIES TIMEOUT 120 LABELS public)
endforeach()
