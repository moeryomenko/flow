#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <flow/ext/queue.hpp>
#if !defined(FLOW_QUEUE_OVERLAY_ID) ||                                         \
    FLOW_QUEUE_OVERLAY_ID != FLOW_QUEUE_EXPECTED_ID
#error "Unexpected queue variant in benchmark"
#endif
#include <latch>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

using Clock = std::chrono::steady_clock;
void check(bool b) {
  if (!b)
    std::abort();
}

struct sample {
  std::clock_t cpu;
  Clock::time_point wall;
  void begin() {
    cpu = std::clock();
    wall = Clock::now();
  }
  void end(int n) const {
    const auto ns =
        std::chrono::duration<double, std::nano>(Clock::now() - wall).count();

    const auto ticks = std::clock() - cpu;
    std::printf("%.4f,%.4f\n", ns / n,
                static_cast<double>(ticks) * 1e9 / CLOCKS_PER_SEC / n);
  }
};

int parse(std::string_view text) {
  int value{};

  const auto end = text.data() + text.size();
  const auto [last, error] = std::from_chars(text.data(), end, value);
  check(error == std::errc{} && last == end);

  return value;
}

int main(int argc, char **argv) {
  check(argc == 5);

  const int p = parse(argv[1]), c = parse(argv[2]);
  const int k = parse(argv[3]), n = parse(argv[4]);
  check(n > 0 && k > 0 &&
        ((p == 0 && c == 0) || (p > 0 && c > 0 && n % p == 0)));
  flow::bounded_queue<int> q(k);

  sample t;
  if (!p) {
    t.begin();

    for (int i = 0; i < n; ++i) {
      check(q.push(i));
      check(q.pop() == i);
    }

    t.end(n);

    q.close();

    return 0;
  }

  std::latch ready(p + c), go(1), sent(p), done(c);
  std::vector<std::vector<int>> ids(c, std::vector<int>(n));

  struct alignas(64) counter {
    int value = 0;
  };

  std::vector<counter> counts(c);

  std::vector<std::jthread> threads;

  threads.reserve(static_cast<std::size_t>(p) + c);
  for (int i = 0; i < c; ++i)
    threads.emplace_back([&, i] {
      auto *dst = ids[i].data();

      ready.count_down();

      go.wait();

      int pos = 0;
      while (auto x = q.pop()) {
        check(pos < n);
        dst[pos++] = *x;
      }

      counts[i].value = pos;

      done.count_down();
    });

  for (int i = 0; i < p; ++i)
    threads.emplace_back([&, i] {
      ready.count_down();

      go.wait();

      for (int j = 0; j < n / p; ++j)
        check(q.push(i * (n / p) + j));

      sent.count_down();
    });

  ready.wait();

  t.begin();

  go.count_down();

  sent.wait();

  q.close();

  done.wait();

  t.end(n);

  threads.clear();

  std::vector<unsigned char> seen(n);

  std::vector<int> last(p, -1);

  int total = 0;

  for (int i = 0; i < c; ++i)
    for (int j = 0; j < counts[i].value; ++j) {
      int id = ids[i][j];
      check(id >= 0 && id < n && !seen[id]++);

      ++total;

      if (c == 1) {
        int producer = id / (n / p);
        check(last[producer] < id);
        last[producer] = id;
      }
    }

  check(total == n && !q.pop());
}
