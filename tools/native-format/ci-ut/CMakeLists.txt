cmake_minimum_required(VERSION 4.4)
project(flow_format_ci_ut LANGUAGES NONE)

if(NOT IS_ABSOLUTE "${FLOW_UT_OUTPUT}")
  message(FATAL_ERROR "FLOW_UT_OUTPUT must be an absolute path")
endif()

unset(flow_ci_ut_include CACHE)

if(FLOW_UT_HINT)
  find_path(
    flow_ci_ut_include boost/ut.hpp
    PATHS "${FLOW_UT_HINT}"
    NO_DEFAULT_PATH
    REQUIRED
  )
else()
  find_path(flow_ci_ut_include boost/ut.hpp REQUIRED)
endif()
file(SHA256 "${flow_ci_ut_include}/boost/ut.hpp" flow_ci_ut_hash)

if(NOT flow_ci_ut_hash STREQUAL "5be9e228ba9055917e5c98a042858ae624ca9285e985b8297bd3ac2e2e49967d")
  message(FATAL_ERROR "Boost.UT header does not match the pinned revision")
endif()
file(MAKE_DIRECTORY "${FLOW_UT_OUTPUT}/boost")
file(
  COPY_FILE
  "${flow_ci_ut_include}/boost/ut.hpp"
  "${FLOW_UT_OUTPUT}/boost/ut.hpp"
  ONLY_IF_DIFFERENT
)
