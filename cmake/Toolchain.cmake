function(sched_flow_check_toolchain configuration)
  set(CMAKE_TRY_COMPILE_CONFIGURATION "${configuration}")
  set(configuration_label "${configuration}")
  if(configuration_label STREQUAL "")
    set(configuration_label "<none>")
  endif()
  set(probe_flags -DCMAKE_CXX_SCAN_FOR_MODULES=OFF -DCMAKE_CXX_MODULE_STD=OFF)
  if(multi_config)
    # try_compile's scratch project otherwise has only the generator defaults.
    list(APPEND probe_flags "-DCMAKE_CONFIGURATION_TYPES:STRING=${configuration}")
  endif()
  set(CMAKE_CXX_STANDARD 23)
  set(CMAKE_CXX_STANDARD_REQUIRED ON)
  set(CMAKE_CXX_EXTENSIONS OFF)

  try_compile(supports_hosted_baseline
    SOURCE_FROM_CONTENT baseline.cpp [=[
      #include <expected>
      #include <typeinfo>

      #if !defined(__cpp_lib_expected) || __cpp_lib_expected < 202202L
      #error C++23 std::expected is required
      #endif
      #if !defined(__cpp_exceptions) && !defined(_CPPUNWIND)
      #error C++ exceptions must be enabled
      #endif
      #if !defined(__cpp_rtti) && !defined(_CPPRTTI)
      #error C++ RTTI must be enabled
      #endif

      struct Base { virtual ~Base() = default; };
      struct Derived : Base {};

      int main() {
        std::expected<int, int> value(0);
        Derived derived;
        const Base& base = derived;
        try {
          if (typeid(base) != typeid(Derived)) {
            throw 1;
          }
        } catch (int error) {
          return error;
        }
        return *value;
      }
    ]=]
    CMAKE_FLAGS ${probe_flags}
    LOG_DESCRIPTION "Sched-Flow C++23 hosted baseline (${configuration_label})"
    NO_CACHE
    OUTPUT_VARIABLE probe_output
  )
  if(NOT supports_hosted_baseline)
    message(FATAL_ERROR
      "sched-flow requires C++23 std::expected, exceptions and RTTI in the "
      "producer's toolchain.\n"
      "Rejected build configuration '${configuration_label}'.\n${probe_output}")
  endif()

  try_compile(supports_core_contract
    SOURCE_FROM_FILE core-contract.cpp "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/core-contract.cpp"
    CMAKE_FLAGS ${probe_flags}
      "-DINCLUDE_DIRECTORIES:STRING=${PROJECT_SOURCE_DIR}/include"
    LINK_LIBRARIES Threads::Threads
    LOG_DESCRIPTION "Sched-Flow C++23 core contract (${configuration_label})"
    NO_CACHE
    OUTPUT_VARIABLE probe_output
  )
  if(NOT supports_core_contract)
    message(FATAL_ERROR
      "sched-flow requires a producer toolchain that can compile its C++23 "
      "core headers, including unstoppable_token, static forwarding queries "
      "with non-default-constructible keys and the internal C++23 wait probe.\n"
      "Rejected build configuration '${configuration_label}'.\n${probe_output}")
  endif()

  foreach(library IN ITEMS "__GLIBCXX__;libstdc++" "_LIBCPP_VERSION;libc++"
                           "_MSVC_STL_VERSION;MSVC STL")
    list(GET library 0 macro_name)
    list(GET library 1 library_name)
    try_compile(matches_library
      SOURCE_FROM_CONTENT stdlib.cpp
        "#include <version>\n#ifndef ${macro_name}\n#error Different standard library\n#endif\nint main() {}"
      CMAKE_FLAGS ${probe_flags}
      LOG_DESCRIPTION "Sched-Flow ${library_name} detection (${configuration_label})"
      NO_CACHE
    )
    if(matches_library)
      set(SCHED_FLOW_STANDARD_LIBRARY "${library_name}" PARENT_SCOPE)
      return()
    endif()
  endforeach()
  message(FATAL_ERROR
    "Could not identify the C++ standard library for sched-flow configuration '${configuration_label}'.")
endfunction()

get_property(multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
if(multi_config)
  set(configurations "${CMAKE_CONFIGURATION_TYPES}")
else()
  set(configurations "${CMAKE_BUILD_TYPE}")
endif()

if(configurations STREQUAL "")
  sched_flow_check_toolchain("")
else()
  set(standard_libraries)
  foreach(configuration IN LISTS configurations)
    sched_flow_check_toolchain("${configuration}")
    list(APPEND standard_libraries "${SCHED_FLOW_STANDARD_LIBRARY}")
  endforeach()
  list(REMOVE_DUPLICATES standard_libraries)
  list(JOIN standard_libraries ", " SCHED_FLOW_STANDARD_LIBRARY)
endif()
