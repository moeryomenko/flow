#pragma once

#include <flow/execution.hpp>
#include <functional>
#include <type_traits>
#include <utility>

namespace contract_test {
namespace ex = flow::execution;
struct failure {
  bool throws;
  explicit failure(bool throws = false) noexcept : throws(throws) {}
  failure(failure &&other) : throws(other.throws) {
    if (throws)
      throw 17;
  }
};
enum class delivery { value, error, stopped };
struct target_scheduler {
  using scheduler_concept = ex::scheduler_tag;
  auto query(ex::get_forward_progress_guarantee_t) const noexcept {
    return ex::forward_progress_guarantee::weakly_parallel;
  }

  delivery result;
  bool *started;
  bool throw_connect = false;
  std::function<void()> *pending = nullptr;
  bool throw_cause = false;
  bool *masked = nullptr;
  bool operator==(const target_scheduler &) const = default;
  struct sender;
  sender schedule() const noexcept;
};
struct target_scheduler::sender {
  using sender_concept = ex::sender_tag;
  using completion_signatures =
      ex::completion_signatures<ex::set_value_t(), ex::set_error_t(failure),
                                ex::set_stopped_t()>;
  target_scheduler scheduler;
  template <class Self, class... Env>
  static consteval auto get_completion_signatures() {
    return completion_signatures{};
  }
  struct attrs {
    target_scheduler scheduler;
    template <class... Env>
    auto query(ex::get_completion_scheduler_t<ex::set_value_t>,
               const Env &...) const noexcept {
      return scheduler;
    }
  };
  auto get_env() const noexcept { return attrs{scheduler}; }
  template <class R> struct operation {
    using operation_state_concept = ex::operation_state_tag;
    target_scheduler scheduler;
    R receiver;
    void start() & noexcept {
      *scheduler.started = true;
      if (scheduler.masked) {
        *scheduler.masked =
            !ex::get_stop_token(ex::get_env(receiver)).stop_possible();
      }
      if (scheduler.pending) {
        *scheduler.pending = [this]() noexcept { finish(); };
      } else {
        finish();
      }
    }
    void finish() noexcept {
      switch (scheduler.result) {
      case delivery::value:
        ex::set_value(std::move(receiver));

        return;
      case delivery::error:
        ex::set_error(std::move(receiver), failure{scheduler.throw_cause});

        return;
      case delivery::stopped:
        ex::set_stopped(std::move(receiver));

        return;
      }
    }
  };
  template <class R>
  auto connect(R &&receiver) && -> operation<std::decay_t<R>> {
    if (scheduler.throw_connect)
      throw failure{};

    return {scheduler, std::forward<R>(receiver)};
  }
};
inline auto target_scheduler::schedule() const noexcept -> sender {
  return {*this};
}

} // namespace contract_test
