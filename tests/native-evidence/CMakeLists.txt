option(
  FLOW_REPORTER_FETCH_JSON "Allow fetching the pinned reporter JSON dependency"
  OFF
)

if(NOT TARGET nlohmann_json::nlohmann_json)
  find_package(nlohmann_json 3.12 CONFIG QUIET)

  if(NOT nlohmann_json_FOUND)
    if(NOT FLOW_REPORTER_FETCH_JSON)
      message(
        FATAL_ERROR
        "nlohmann_json >= 3.12 is required; provide it or enable FLOW_REPORTER_FETCH_JSON"
      )
    endif()

    include(FetchContent)
    set(JSON_BuildTests OFF)
    set(JSON_Install OFF)

    # nlohmann/json 3.12.0, MIT license; upstream release archive.
    FetchContent_Declare(
      nlohmann_json
      URL https://github.com/nlohmann/json/releases/download/v3.12.0/json.tar.xz
      URL_HASH
      SHA256=42f6e95cad6ec532fd372391373363b62a14af6d771056dbfc86160e6dfff7aa
      EXCLUDE_FROM_ALL
    )
    FetchContent_MakeAvailable(nlohmann_json)
  endif()
endif()

option(
  FLOW_TEST_FETCH_PUGIXML "Allow fetching the pinned test XML dependency"
  OFF
)

find_package(pugixml 1.14 CONFIG QUIET)

if(NOT pugixml_FOUND)
  if(NOT FLOW_TEST_FETCH_PUGIXML)
    message(
      FATAL_ERROR
      "pugixml >= 1.14 is required; provide it or enable FLOW_TEST_FETCH_PUGIXML"
    )
  endif()

  function(flow_fetch_test_pugixml)
    include(FetchContent)
    set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
    set(BUILD_SHARED_LIBS OFF)
    set(PUGIXML_BUILD_TESTS OFF)

    # pugixml 1.14, MIT license; upstream release tag archive.
    FetchContent_Declare(
      pugixml
      URL https://github.com/zeux/pugixml/archive/refs/tags/v1.14.tar.gz
      URL_HASH
      SHA256=610f98375424b5614754a6f34a491adbddaaec074e9044577d965160ec103d2e
      EXCLUDE_FROM_ALL
    )
    FetchContent_MakeAvailable(pugixml)
  endfunction()
  flow_fetch_test_pugixml()
endif()
find_path(BOOST_UT_INCLUDE_DIR boost/ut.hpp HINTS "${FLOW_UT_INCLUDE}" REQUIRED)

add_library(flow-evidence-verifier STATIC verify.cpp)
target_compile_features(flow-evidence-verifier PUBLIC cxx_std_23)
target_link_libraries(
  flow-evidence-verifier
  PUBLIC nlohmann_json::nlohmann_json
  PRIVATE pugixml::pugixml
)
set_target_properties(
  flow-evidence-verifier
  PROPERTIES
  CXX_EXTENSIONS
  OFF
  CXX_SCAN_FOR_MODULES
  OFF
)

add_executable(flow-ctest-evidence ../ctest-evidence.cpp)
target_link_libraries(flow-ctest-evidence PRIVATE flow-evidence-verifier)
set_target_properties(
  flow-ctest-evidence
  PROPERTIES
  CXX_EXTENSIONS
  OFF
  CXX_SCAN_FOR_MODULES
  OFF
)

add_executable(flow-evidence-controls controls.cpp)
target_compile_features(flow-evidence-controls PRIVATE cxx_std_23)
target_include_directories(
  flow-evidence-controls
  SYSTEM
  PRIVATE "${BOOST_UT_INCLUDE_DIR}"
)
target_link_libraries(flow-evidence-controls PRIVATE flow-evidence-verifier)
set_target_properties(
  flow-evidence-controls
  PROPERTIES
  CXX_EXTENSIONS
  OFF
  CXX_SCAN_FOR_MODULES
  OFF
)
add_test(
  NAME flow.evidence-verifier-controls
  COMMAND flow-evidence-controls "${CMAKE_CURRENT_BINARY_DIR}/fixtures"
)
set_tests_properties(
  flow.evidence-verifier-controls
  PROPERTIES
  LABELS unit
  TIMEOUT
  20
)
