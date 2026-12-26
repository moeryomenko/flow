#include <atomic>
#include <cstdio>
#include <cstdlib>
// Every counter update runs under the same queue lock. Read after quiescence.
namespace metrics {
inline unsigned long long notifications{}, waits{};
}
#include <flow/ext/queue.hpp>
#if !defined(FLOW_QUEUE_OVERLAY_ID) ||                                         \
    FLOW_QUEUE_OVERLAY_ID != FLOW_QUEUE_EXPECTED_ID
#error "Unexpected queue variant in benchmark"
#endif

int main() {
  for (int k : {1, 3, 64}) {
    flow::bounded_queue<int> q(k);

    metrics::notifications = metrics::waits = 0;

    for (int i = 0; i < 400000; ++i) {
      if (!q.push(i) || q.pop() != i)
        std::abort();
    }

    const auto calls = metrics::notifications;

    q.close();
    constexpr bool parent = FLOW_QUEUE_EXPECTED_ID == 5;
    if (metrics::waits || calls != (parent ? 800000u : 0u) ||
        metrics::notifications - calls != (parent ? 1u : 0u))
      return EXIT_FAILURE;
    std::printf("%d,400000,%llu,%llu,%llu\n", k, metrics::waits, calls,
                metrics::notifications - calls);
  }
}
