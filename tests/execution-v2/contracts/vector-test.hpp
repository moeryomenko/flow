#pragma once

#include <flow/cpu.hpp>
#include <flow/execution/hosted.hpp>

#include <cstdio>
#include <string_view>
#include <thread>
#include <utility>

namespace vector_test {
// Publish successful test work from the single worker. This keeps the
// worker out of its retirement critical section during publication.
// Retry only setup contention, never dispatch or a failure of the work.
template <class Sender>
auto submit(flow::execution::fixed_thread_pool &pool, Sender sender) {
  namespace ex = flow::execution;

  bool entered = false;

  for (int attempt = 0;; ++attempt) {
    try {
      return ex::sync_wait(
          ex::let_value(ex::schedule(pool.get_scheduler()), [&] {
            entered = true;
            return std::move(sender);
          }));
    } catch (ex::fixed_pool_error error) {
      if (entered || error != ex::fixed_pool_error::busy || attempt == 127)
        throw;

      std::this_thread::yield();
    }
  }
}

struct reason {
  const char *stage;
  const char *code;
};

inline auto explain(flow::cpu::vector_status status) -> reason {
  using enum flow::cpu::vector_status;

  switch (status) {
  case ready:
    return {"dispatch", "ready"};
  case backend_unavailable:
    return {"platform", "backend_unavailable"};
  case affinity_unavailable:
    return {"affinity", "affinity_unavailable"};
  case topology_unavailable:
    return {"topology", "topology_unavailable"};
  case invalid_topology:
    return {"topology", "invalid_topology"};
  case insufficient_cores:
    return {"topology", "insufficient_cores"};
  case bind_failed:
    return {"affinity", "bind_failed"};
  case mask_mismatch:
    return {"affinity", "mask_mismatch"};
  case unsupported_isa:
    return {"isa", "unsupported_isa"};
  case invalid_request:
    break;
  }

  return {"request", "invalid"};
}

template <class Run> int hardware(std::string_view policy, Run run) {
  using enum flow::cpu::vector_status;

  if (policy != "auto" && policy != "required")
    return 2;

  const auto q = flow::cpu::qualify_vector_pool(1, flow::cpu::vector_isa::avx2);

  const auto [stage, code] = explain(q.status);
  std::printf("VES {\"stage\":\"%s\",\"reason\":\"%s\",\"allowed\":%zu,"
              "\"cores\":%zu,\"verified\":%zu,\"workers\":1,\"isa\":\"avx2\","
              "\"policy\":\"%s\"}\n",
              stage, code, q.allowed, q.cores, q.verified,
              policy == "auto" ? "auto" : "required");
  std::fflush(stdout);
  if (q.status != ready)
    return policy == "auto" && q.status != invalid_request &&
                   q.status != invalid_topology
               ? 77
               : 1;

  run();

  return 0;
}
} // namespace vector_test
