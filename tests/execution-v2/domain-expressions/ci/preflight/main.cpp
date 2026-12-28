#include <atomic>
#include <memory>
#include <thread>
int main() {
  auto value = std::make_unique<int>(42);

  std::atomic<int> calls{0};
  std::thread worker(
      [&calls] { calls.fetch_add(1, std::memory_order_relaxed); });
  worker.join();

  return *value == 42 && calls.load(std::memory_order_relaxed) == 1 ? 0 : 1;
}
