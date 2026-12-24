#include <flow/execution.hpp>

#include <stdexcept>
#include <tuple>
#include <utility>

namespace ex = flow::execution;

struct reading {
  using sender_concept = ex::sender_tag;
  bool cancelled;

  template <class Self, class... Env>
  static consteval auto get_completion_signatures() {
    return ex::completion_signatures<ex::set_value_t(int),
                                     ex::set_stopped_t()>{};
  }

  template <class R> struct operation {
    using operation_state_concept = ex::operation_state_tag;
    bool cancelled;
    R receiver;

    void start() & noexcept {
      if (cancelled) {
        ex::set_stopped(std::move(receiver));
      } else {
        ex::set_value(std::move(receiver), 42);
      }
    }
  };

  template <class R> auto connect(R receiver) const noexcept {
    return operation<R>{cancelled, std::move(receiver)};
  }
};

int main() {
  auto error =
      ex::just_error(41) | ex::upon_error([](int v) noexcept { return v + 1; });

  auto stop =
      ex::just_stopped() | ex::upon_stopped([]() noexcept { return 42; });

  auto a = ex::sync_wait(std::move(error));

  auto b = ex::sync_wait(std::move(stop));
  if (!a || !b || std::get<0>(*a) != 42 || std::get<0>(*b) != 42)
    return 1;

  if (ex::sync_wait(reading{true}).has_value())
    return 2;

  auto broken = ex::just() | ex::then([]() -> int {
                  throw std::runtime_error("sensor unavailable");
                });
  try {
    (void)ex::sync_wait(std::move(broken));
  } catch (const std::runtime_error &) {
    return 0;
  }

  return 3;
}
