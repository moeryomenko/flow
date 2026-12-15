#pragma once

namespace sched_flow::v2::execution::detail {

struct wait_assist {
  void *agent;
  bool (*help_one)(void *) noexcept;
};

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

} // namespace sched_flow::v2::execution::detail
