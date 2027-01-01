include(CMakePackageConfigHelpers)

if(IS_ABSOLUTE "${CMAKE_INSTALL_INCLUDEDIR}" OR IS_ABSOLUTE "${CMAKE_INSTALL_LIBDIR}" OR
   IS_ABSOLUTE "${CMAKE_INSTALL_BINDIR}")
  message(FATAL_ERROR
    "The relocatable flow package requires relative include, library and runtime install directories.")
endif()

set(package_dir "${CMAKE_INSTALL_LIBDIR}/cmake/flow")
set(package_build_dir "${PROJECT_BINARY_DIR}/package")
set(design_revision "1.1")

set(bulk_available FALSE)
set(bulk_module "")
set(bulk_header "")
set(bulk_details "")
if(FLOW_ENABLE_BULK)
  set(bulk_available TRUE)
  set(bulk_module [=[, "BULK"]=])
  set(bulk_header [=[, "flow/ext/bulk.hpp"]=])
  set(bulk_details [=[,
    "BULK": {
      "facilities": ["bulk", "bulk_chunked", "bulk_unchunked"],
      "policies": ["seq", "unseq", "par", "par_unseq"],
      "exceptions_disabled_forms": ["bulk", "bulk_chunked", "bulk_unchunked"],
      "static_binding": "checked_static_connection",
      "caller_backed": true,
      "execution": "serial fallback on predecessor completion",
      "max_live_chunks": 1,
      "max_chunk_elements": 256
    }]=])
endif()

set(linux_uring_available FALSE)
set(linux_uring_target "")
set(linux_uring_headers "")
set(linux_liburing_manifest null)
set(runtime_target "")
set(runtime_header "")
set(runtime_details "")
set(transport_available FALSE)
set(transport_target "")
set(transport_header "")
set(transport_details "")
if(TARGET flow-transport)
  set(transport_available TRUE)
  set(transport_target [=[, "flow::transport"]=])
  set(transport_header [=[, "flow/transport.hpp"]=])
  string(CONCAT transport_details
    ",\n    \"TRANSPORT\": {\n"
    "      \"facilities\": [\"resolve\", \"initiate\", \"listen\", \"accept\", \"framed_messages\"],\n"
    "      \"openssl\": \"${FLOW_TRANSPORT_OPENSSL_VERSION}\",\n"
    "      \"c_ares\": \"${FLOW_TRANSPORT_CARES_VERSION}\",\n"
    "      \"authenticated_tls_default\": true,\n"
    "      \"early_data\": false,\n"
    "      \"rendezvous\": false\n"
    "    }")
endif()
if(TARGET flow-linux-uring)
  set(linux_uring_available TRUE)
  set(linux_uring_target [=[, "flow::linux_uring"]=])
  set(linux_uring_headers [=[, "flow/files.hpp", "flow/linux_uring.hpp", "flow/linux_uring/net.hpp"]=])
  set(uring_polling_options [=[["SQPOLL", "IOPOLL", "minimum-wait", "io-wq-limits"]]=])
  get_target_property(zcrx_interface flow-linux-uring FLOW_URING_HAS_ZCRX)
  set(zcrx_interface_json false)
  if(zcrx_interface)
    set(zcrx_interface_json true)
  endif()
  string(CONCAT linux_liburing_manifest
    "{\"interface_baseline\": \"Linux io_uring\", "
    "\"build_version_pin\": \"${FLOW_LIBURING_VERSION}\", "
    "\"runtime_validation\": \"live_capabilities_with_optional_kernel_pin\", "
    "\"installed_provider\": true, "
    "\"facilities\": [\"FILE\", \"NET\", \"STREAM\"], "
    "\"direct_accept\": {\"default\": \"disabled\", "
    "\"activation\": \"explicit_with_live_probe\", "
    "\"slots\": 2, \"peer_metadata\": \"absent\", "
    "\"required_additional_opcodes\": [\"FIXED_FD_INSTALL\"]}, "
    "\"receive_stream_profiles\": {\"default\": \"one_shot\", "
    "\"optional_selection\": \"explicit_development_probe\", "
    "\"certified_optional_profiles\": []}, "
    "\"bundle_profiles\": {\"default\": \"disabled\", "
    "\"optional_selection\": [\"explicit_development_probe\", \"explicit_segmented_with_live_probe\"], "
    "\"receive_groups\": 8, \"receive_entries_per_group\": 2, "
    "\"send_batches_per_context\": 1, \"send_entries_per_batch\": 4, "
    "\"extra_cqes\": 3, \"segmented_send_physical_entries\": 512, "
    "\"segments_per_lease\": 128, \"segmented_extra_cqes\": 511, "
    "\"named_send_physical_entries\": 512, "
    "\"named_send_segments_per_lease\": 128, \"named_extra_cqes\": 511, "
    "\"certified_optional_profiles\": []}, "
    "\"development_probe\": \"explicit\", "
    "\"hardware_zero_copy_receive\": {\"enabled\": false, "
    "\"build_interface\": ${zcrx_interface_json}}, "
     "\"polling_options\": ${uring_polling_options}, "
     "\"development_polling_options\": ${uring_polling_options}, "
     "\"separate_file_batch_issuer\": {\"default\": \"disabled\", "
     "\"activation\": \"explicit_with_minimum_wait\", "
     "\"entry_points\": [\"start_polling\", \"start_polling_with_capabilities\", \"start_polling_development_probe\"], "
     "\"setup\": \"normal\", \"completion_count_range\": [2, 8], "
     "\"max_minimum_wait_us\": 1000, "
     "\"helper_threads\": 1, \"extra_rings\": 1, \"extra_eventfds\": 1, "
     "\"helper_sq_entries\": 32, \"helper_cq_entries\": 64, "
     "\"bridge_entries_per_direction\": 64, "
     "\"compatible_with_sqpoll_iopoll_or_io_wq_overrides\": false, "
     "\"cancellation_dispatch\": \"next_data_turn\", "
     "\"release_performance_qualified\": false}}"
  )
endif()
if(TARGET flow-runtime)
  set(runtime_target [=[, "flow::runtime"]=])
  set(runtime_header [=[, "flow/runtime.hpp", "flow/runtime-provider.hpp", "flow/provider.h"]=])
  set(runtime_details [=[,
    "RT": {
      "facilities": ["managed_flow", "managed_file_affine", "schedule", "schedule_at",
                     "request_shutdown", "shutdown_status", "when_quiescent", "join",
                     "managed_provider_task", "fixed_cpu_admission",
                     "managed_task_charge",
                     "submit_flow", "runtime_flow_report", "runtime_flow_failure"],
      "task_provider": {"abi_version": 1, "module_owner": "application",
                        "supports_direct_link": true},
      "agent_modes": ["caller-driven", "runtime-owned"],
      "caller_backed": true,
      "exceptions_disabled_forms": true,
      "limits": {"managed_flows": 1, "flow_nodes": 16, "flow_edges": 64,
                 "flow_accesses": 64, "flow_resources": 16,
                 "io_shards": 1, "cpu_workers": 1, "owned_files": 2}
    }]=])
endif()

configure_package_config_file(
  "${CMAKE_CURRENT_LIST_DIR}/flow-config.cmake.in"
  "${package_build_dir}/flow-config.cmake"
  INSTALL_DESTINATION "${package_dir}"
  NO_SET_AND_CHECK_MACRO
)
write_basic_package_version_file(
  "${package_build_dir}/flow-config-version.cmake"
  VERSION "${PROJECT_VERSION}"
  COMPATIBILITY SemanticVersion
)
set(arena_linux_support false)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  set(arena_linux_support true)
endif()
set(native_vector false)
set(vector_variants "[]")
set(vector_kernels "[]")
set(vector_requirements "[]")
set(vector_topology null)
set(vector_numeric null)
if(TARGET flow-kernel-avx2)
  set(native_vector true)
  set(vector_variants "[\"avx2\", \"avx2_fma\", \"avx512f\"]")
  set(vector_kernels "[\"affine_f32\", \"probe_u32\", \"positive_square_sum_i32\", \"probe_refill_u32\"]")
  set(vector_requirements
    "[\"avx2: XCR0.XMM+YMM\", \"avx2_fma: AVX2 + FMA\", \"avx512f: AVX2 + FMA + AVX512F + XCR0.opmask+ZMM\"]")
  set(vector_topology "\"opt-in vector placement: one pinned worker per selected physical core\"")
  set(vector_numeric "\"explicit split or fused affine with scoped MXCSR\"")
endif()

set(install_targets flow flow-memory flow-graph flow-io
                     flow-hosted flow-cpu flow-extensions)
set(execution_targets "")
set(execution_headers "")
set(execution_capabilities [=[{"enabled": false}]=])
if(TARGET flow-execution)
  list(APPEND install_targets flow-execution flow-execution-hosted
    flow-execution-profile-registry)
  set(execution_targets [=[, "flow::execution", "flow::execution_hosted"]=])
  set(execution_headers [=[, "flow/execution.hpp", "flow/execution/hosted.hpp", "flow/execution/memory.hpp", "flow/execution/extensions.hpp"]=])
  set(execution_capabilities [=[{
    "enabled": true,
    "namespace": "flow::execution",
    "profile_basis": "WG21 N5050",
    "handoff_storage": {
      "hosted_allocations": 1,
      "checked_connection": true,
      "retained_packet_blocks_reuse": true
    },
    "profile_registry": "shared",
    "status": "partial",
    "components": ["execution", "execution_hosted"],
    "hosted_resources": ["borrowed_run_loop", "fixed_pool_task", "fixed_pool_vector", "manual_execution_context", "kernel_dispatch"],
    "facilities": ["sender_receiver", "environment_queries", "completion_signatures",
                   "domain_transforms", "sender_adaptor_closure",
                   "just", "just_error", "just_stopped", "read_env", "write_env",
                   "unstoppable", "then", "upon_error", "upon_stopped", "let_value",
                   "let_error", "let_stopped", "signature_scheduler_t", "select", "into_variant", "stopped_as_optional",
                   "stopped_as_error", "inline_scheduler", "run_loop", "schedule",
                   "starts_on", "continues_on", "schedule_from", "on", "when_all",
                   "when_all_with_variant", "sync_wait", "sync_wait_with_variant",
                   "bulk", "bulk_chunked", "bulk_unchunked", "scope_association",
                   "scope_token", "simple_counting_scope", "counting_scope",
                   "associate", "spawn", "spawn_future", "awaitable_connect",
                   "get_await_completion_adaptor", "as_awaitable", "with_awaitable_senders",
                   "affine", "task_scheduler", "with_error", "task", "parallel_scheduler",
                   "get_parallel_scheduler", "parallel_scheduler_replacement",
                   "if_then_else", "register_probe_pair", "dispatch_on_vector", "enable_passive_domain", "with_memory_resource", "schedule_with_resource", "bounded_queue",
                   "finally", "finally_always", "with_resource", "split", "when_any",
                   "repeat_n", "schedule_at", "schedule_after", "timeout_after",
                   "consumption_limits", "consumption_storage", "consumption_layout",
                   "admit_on", "admit_with", "promise_without_await_transform", "sequence_sender_tag",
                   "sequence_sender", "set_next", "subscribe", "sequence_one",
                   "iterate", "from_next", "transform_each",
                   "any_sequence_of", "item_types", "sequence_traits", "item_types_of_t", "get_item_types",
                   "sequence_sender_in", "sequence_receiver_of", "sequence_sender_to", "adapt_each",
                   "empty_sequence", "ignore_all_values", "async_commit", "bounded_transform",
                   "merge_limits", "merge", "merge_each", "flat_map", "sequence_env", "bounded_reduce", "bounded_merge", "bounded_merge_each", "buffer",
                   "batch", "window", "take", "take_until",
                   "filter_each", "retry", "rate_limit", "rate_quota",
                   "bounded_consume", "async_semaphore", "async_acquire", "async_semaphore::permit",
                   "deliver_on_preserving", "any_sender", "static_connection"]
  }]=])
  string(JSON execution_capabilities SET "${execution_capabilities}"
    language_profile "\"${FLOW_EXECUTION_PROFILE}\"")
  if(FLOW_EXECUTION_PROFILE STREQUAL "clang-compat")
    string(JSON execution_capabilities SET "${execution_capabilities}"
      signature_discovery [=["clang-compat"]=])
  elseif(FLOW_EXECUTION_PROFILE STREQUAL "portable")
    string(JSON execution_capabilities SET "${execution_capabilities}"
      signature_discovery [=["type-based"]=])
  endif()
  if(TARGET flow-execution-runtime)
    string(APPEND execution_targets [=[, "flow::execution_runtime"]=])
    string(APPEND execution_headers [=[, "flow/execution/runtime.hpp"]=])
    string(JSON execution_capabilities SET "${execution_capabilities}"
      components 2 [=["execution_runtime"]=])
    string(JSON execution_capabilities SET "${execution_capabilities}"
      runtime_resources [=[["task", "vector", "io", "managed_flow", "transform_file", "when_quiescent", "files", "sockets"]]=])
  endif()
endif()
set(try_schedule_profile "")
set(try_schedule_provider "")
set(try_schedule_target "")
set(try_schedule_header "")
set(try_schedule_details "")
set(compiler_assistance "null")
if(TARGET flow-compiler)
  set(compiler_assistance "{\"frontend\": \"Clang LibTooling ${FLOW_CLANG_LIBRARY_VERSION}\", \"annotation_schema\": 2, \"evidence_level\": \"compiler_local\", \"installed\": false}")
endif()
if(FLOW_ENABLE_TRY_SCHEDULE)
  list(APPEND install_targets flow-try-schedule)
  set(try_schedule_profile [=[, "TRY-SCHEDULE"]=])
  set(try_schedule_provider "\"linux_x86_64_signal_slot\"")
  set(try_schedule_target [=[, "flow::try_schedule"]=])
  set(try_schedule_header [=[, "flow/try_schedule.hpp"]=])
  if(TARGET flow-execution)
    string(APPEND execution_headers [=[, "flow/execution/try_schedule.hpp"]=])
  endif()
  set(try_schedule_details [=[,
    "TRY-SCHEDULE": {
      "scheduler": "signal_scheduler",
      "receiver": "signal_schedule_receiver",
      "stop_token": "never_stop_token",
      "capacity_per_slot": 1,
      "completion": "inline",
      "configuration": "native Linux x86-64 Release, static provider, audited start",
      "libc": "glibc 2.44",
      "standard_library": "libstdc++ 16 (20260810)"
    }]=])
endif()
if(FLOW_ENABLE_TRY_SCHEDULE)
  # Publish the opt-in manifest only after the provider's machine-code audit.
  set(selected_manifest "${package_build_dir}/features-selected.json")
  configure_file("${CMAKE_CURRENT_LIST_DIR}/features.json.in" "${selected_manifest}" @ONLY)
  set(try_schedule_audit "${PROJECT_SOURCE_DIR}/src/try_schedule/audit.cmake")
  add_custom_command(OUTPUT "${feature_manifest}"
    COMMAND "${CMAKE_COMMAND}" -E rm -f "${feature_manifest}"
    COMMAND "${CMAKE_COMMAND}"
      "-Dobjdump=${FLOW_TRY_OBJDUMP}" "-Dartifact=$<TARGET_FILE:flow-try-schedule>"
      -P "${try_schedule_audit}"
    COMMAND "${CMAKE_COMMAND}" -E copy "${selected_manifest}" "${feature_manifest}"
    DEPENDS flow-try-schedule "${try_schedule_audit_stamp}" "${selected_manifest}"
    VERBATIM
  )
  add_custom_target(flow-try-schedule-manifest ALL DEPENDS "${feature_manifest}")
  install(CODE "
    string(TOLOWER \"\${CMAKE_INSTALL_CONFIG_NAME}\" try_schedule_install_config)
    if(NOT try_schedule_install_config STREQUAL \"release\")
      message(FATAL_ERROR \"TRY-SCHEDULE requires a Release install; requested '\${CMAKE_INSTALL_CONFIG_NAME}'.\")
    endif()
    execute_process(COMMAND \"${CMAKE_COMMAND}\" -E compare_files
      \"${selected_manifest}\" \"${feature_manifest}\" RESULT_VARIABLE manifest_check)
    if(NOT manifest_check STREQUAL \"0\")
      message(FATAL_ERROR \"TRY-SCHEDULE has no audited feature manifest for this configuration. Build before installing.\")
    endif()
    foreach(artifact IN ITEMS
        \"$<TARGET_OBJECTS:flow-try-schedule-start>\"
        \"$<TARGET_FILE:flow-try-schedule>\")
      execute_process(COMMAND \"${CMAKE_COMMAND}\"
        \"-Dobjdump=${FLOW_TRY_OBJDUMP}\" \"-Dartifact=\${artifact}\"
        -P \"${try_schedule_audit}\" RESULT_VARIABLE audit_result)
      if(NOT audit_result STREQUAL \"0\")
        file(REMOVE \"${feature_manifest}\")
        message(FATAL_ERROR \"TRY-SCHEDULE install requires an audited provider.\")
      endif()
    endforeach()
  ")
else()
  configure_file("${CMAKE_CURRENT_LIST_DIR}/features.json.in" "${feature_manifest}" @ONLY)
endif()
set(toolchain_schema_version 1)
set(toolchain_diagnostic_marker "")
if(FLOW_PERF_OBS_02)
  # The release artifact validator requires schema 1. Instrumented builds
  # have a distinct, explicitly non-release identity without changing it.
  set(toolchain_schema_version 0)
  set(toolchain_diagnostic_marker [=[,
  "diagnostic_only": "PERF-OBS-02",
  "release_eligible": false]=])
endif()
set(toolchain_execution_component "")
if(TARGET flow-execution)
  if(FLOW_EXECUTION_PROFILE STREQUAL "portable")
    set(execution_minimum_standard 23)
  else()
    set(execution_minimum_standard 26)
  endif()
  set(toolchain_execution_component
    ",\n    \"execution\": {\"minimum_cxx_standard\": ${execution_minimum_standard}, \"profile\": \"${FLOW_EXECUTION_PROFILE}\", \"profile_registry\": \"shared\", \"exceptions\": true, \"rtti\": true}")
endif()
configure_file("${CMAKE_CURRENT_LIST_DIR}/toolchain.json.in" "${package_build_dir}/toolchain.json" @ONLY)

install(
  TARGETS ${install_targets}
  EXPORT flow-targets
  ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
  LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
  RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
  FILE_SET HEADERS DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
)
install(
  EXPORT flow-targets
  NAMESPACE flow::
  DESTINATION "${package_dir}"
)
if(linux_uring_available)
  set(native_targets flow-linux-uring)
  if(TARGET flow-runtime)
    list(APPEND native_targets flow-runtime)
  endif()
  if(TARGET flow-execution-runtime)
    list(APPEND native_targets flow-execution-runtime)
  endif()
  install(
    TARGETS ${native_targets}
    EXPORT flow-linux-uring-targets
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    FILE_SET HEADERS DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
  )
  install(
    EXPORT flow-linux-uring-targets
    NAMESPACE flow::
    DESTINATION "${package_dir}"
  )
endif()
if(transport_available)
  install(
    TARGETS flow-transport
    EXPORT flow-transport-targets
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    FILE_SET HEADERS DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
  )
  install(
    EXPORT flow-transport-targets
    NAMESPACE flow::
    DESTINATION "${package_dir}"
  )
endif()
install(
  FILES
    "${package_build_dir}/flow-config.cmake"
    "${package_build_dir}/flow-config-version.cmake"
    "${feature_manifest}"
    "${package_build_dir}/toolchain.json"
  DESTINATION "${package_dir}"
)
install(FILES "${PROJECT_SOURCE_DIR}/LICENSE"
  DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/flow")
