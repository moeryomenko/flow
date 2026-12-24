#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#define FLOW_PROVIDER_NOEXCEPT noexcept
#else
#define FLOW_PROVIDER_NOEXCEPT
#endif

#define FLOW_TASK_PROVIDER_QUERY_V1_SYMBOL "flow_task_provider_query_v1"
#define FLOW_TASK_PROVIDER_ABI_V1 UINT32_C(1)
#define FLOW_TASK_PROVIDER_SUCCESS UINT32_C(0)
#define FLOW_TASK_PROVIDER_FAILED UINT32_C(1)
#define FLOW_TASK_PROVIDER_STOPPED UINT32_C(2)

// Runs one bounded CPU task. The context is borrowed for this call.
typedef uint32_t (*flow_task_provider_run_v1)(
    void *application_context, uint32_t node_id) FLOW_PROVIDER_NOEXCEPT;

typedef struct flow_task_provider_manifest_v1 {
  uint32_t abi_version;
  uint32_t struct_size; // Size in bytes; initialize with sizeof the manifest.
  flow_task_provider_run_v1 run;
} flow_task_provider_manifest_v1;

// Returns an immutable manifest or null. A non-null result must provide
// at least the two fixed header fields, even when reporting a short size.
typedef void const *(*flow_task_provider_query_v1_fn)(void)
    FLOW_PROVIDER_NOEXCEPT;
void const *flow_task_provider_query_v1(void) FLOW_PROVIDER_NOEXCEPT;

#undef FLOW_PROVIDER_NOEXCEPT
#ifdef __cplusplus
}
#endif
