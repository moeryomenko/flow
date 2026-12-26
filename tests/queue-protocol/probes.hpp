#pragma once
#include <atomic>
#include <cstdio>
#include <semaphore>
#include <source_location>

namespace probe {
struct gate {
  std::binary_semaphore entered{0}, resume{0};
  std::atomic<unsigned> *word{};
  unsigned wanted{};
  void pause() noexcept {
    entered.release();
    resume.acquire();
  }
  void
  await(std::source_location loc = std::source_location::current()) noexcept {
    std::fprintf(stderr, "waiting at %s line %u\n", loc.function_name(),
                 static_cast<unsigned>(loc.line()));
    entered.acquire();
    std::fprintf(stderr, "entered gate, predicate=%u\n", wanted);
  }
  void release() noexcept { resume.release(); }
  unsigned current() const { return word->load(std::memory_order_relaxed); }
};
inline thread_local gate *before{}, *next_before{}, *after{}, *registration{},
    *dispatch{};
inline std::atomic<unsigned> notifications{};
inline void once(gate *&at) noexcept {
  if (!at)
    return;
  auto *g = at;
  at = nullptr;
  g->pause();
}
inline void before_wait(unsigned w, std::atomic<unsigned> &word) noexcept {
  if (before) {
    before->word = &word;
    before->wanted = w;
    once(before);
    before = next_before;
    next_before = nullptr;
  }
}
inline void after_wait(unsigned) noexcept { once(after); }
inline void registered() noexcept { once(registration); }
inline void dispatching() noexcept { once(dispatch); }
inline void notified(unsigned) noexcept {
  notifications.fetch_add(1, std::memory_order_relaxed);
}
} // namespace probe
