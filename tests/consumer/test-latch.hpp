#pragma once

#include <condition_variable>
#include <cstddef>
#include <mutex>

namespace sched_flow_test {

// Keep the fixture handoff visible to TSan on standard libraries whose latch
// wait path does not expose the acquire to the sanitizer.
class test_latch {
public:
  explicit test_latch(std::size_t count) : remaining_(count) {}

  void count_down() {
    std::lock_guard lock(mutex_);

    if (--remaining_ == 0)
      ready_.notify_all();
  }

  void wait() {
    std::unique_lock lock(mutex_);
    ready_.wait(lock, [this] { return remaining_ == 0; });
  }

  bool try_wait() {
    std::lock_guard lock(mutex_);
    return remaining_ == 0;
  }

  void arrive_and_wait() {
    count_down();
    wait();
  }

private:
  std::mutex mutex_;
  std::condition_variable ready_;
  std::size_t remaining_;
};

} // namespace sched_flow_test
