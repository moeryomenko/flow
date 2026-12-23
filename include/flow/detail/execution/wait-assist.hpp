#pragma once

#include <atomic>

namespace flow::execution::detail {

struct wait_assist {
  void *agent;
  // False means no selection and an armed event; true means one dispatch
  // with no registration. Disarm before running any further callback.
  bool (*help_or_arm)(void *, std::atomic<unsigned> &) noexcept;
  void (*disarm)(void *, std::atomic<unsigned> &) noexcept;
};

// A portable hosted worker is helpable after its current entry is retired.
wait_assist hosted_wait_assist() noexcept;

inline thread_local const wait_assist *current_wait_assist;

class wait_assist_scope {
public:
  explicit wait_assist_scope(wait_assist assist) noexcept
      : assist_(assist), previous_(current_wait_assist) {
    current_wait_assist = &assist_;
  }

  wait_assist_scope(const wait_assist_scope &) = delete;
  auto operator=(const wait_assist_scope &) -> wait_assist_scope & = delete;
  ~wait_assist_scope() { current_wait_assist = previous_; }

private:
  wait_assist assist_;
  const wait_assist *previous_;
};

} // namespace flow::execution::detail
