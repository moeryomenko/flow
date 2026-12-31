#pragma once

#include <flow/execution.hpp>

#include <type_traits>
#include <utility>

namespace completion_fixture {
namespace ex = flow::execution;
using value = ex::set_value_t;

struct sink {
  using receiver_concept = ex::receiver_tag;
  void set_value(auto &&...) && noexcept {}
  void set_error(auto &&) && noexcept {}
  void set_stopped() && noexcept {}
};

template <class Declared, class Emit> struct child {
  using sender_concept = ex::sender_tag;
  template <class Self, class E>
  static consteval auto get_completion_signatures() {
    return ex::completion_signatures<Declared>{};
  }

  template <class R> struct state {
    using operation_state_concept = ex::operation_state_tag;
    R receiver;
    void start() & noexcept { Emit{}(std::move(receiver)); }
  };
  template <class R> auto connect(R r) const { return state<R>{std::move(r)}; }
};

template <class Expected, class Actual, class Emit, class Adaptor>
void exercise(Emit, Adaptor adaptor) {
#if defined(FLOW_COMPLETION_CONTROL)
  using signature = Actual;
#else
  using signature = Expected;
#endif
  auto work = adaptor(child<signature, Emit>{});

  static_assert(ex::detail::sender_to<decltype(work), sink>);

  auto op = ex::connect(std::move(work), sink{});
  ex::start(op);
}
} // namespace completion_fixture
