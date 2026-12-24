#include <boost/ut.hpp>

#include <flow/cpu.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <memory>
#include <span>
#include <thread>
#include <vector>

#include "batch.hpp"

#include <atomic>
#include <memory>
#include <thread>

namespace perf_batch {

std::atomic<bool> reached{}, released{};

void before_notify_for_test() noexcept {
  reached.store(true, std::memory_order_release);
  reached.notify_one();

  while (!released.load(std::memory_order_acquire))
    released.wait(false, std::memory_order_acquire);
}
} // namespace perf_batch

int main() {
  using namespace boost::ut;

  "receiver survives destruction before notification"_test = [] {
    perf_batch::completion record;
    auto owned = std::make_unique<perf_batch::receiver>(&record);
    auto *borrowed = owned.get();
    std::thread thread([borrowed] { std::move(*borrowed).set_value(); });

    while (!perf_batch::reached.load(std::memory_order_acquire))
      perf_batch::reached.wait(false, std::memory_order_acquire);

    owned.reset();

    perf_batch::released.store(true, std::memory_order_release);
    perf_batch::released.notify_one();

    thread.join();

    expect(record.state.load(std::memory_order_acquire) ==
           perf_batch::result::value);
  };

  return cfg<override>.run();
}
