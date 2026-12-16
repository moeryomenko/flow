#include <sched-flow/execution.hpp>

namespace ex = flow::execution;

struct bad_result {
  template <class Tag, class S> int apply_sender(Tag, S &&) const noexcept {
    return 0;
  }
};

struct leaf {
  using sender_concept = ex::sender_tag;
  auto get_env() const noexcept {
    return ex::prop(ex::get_completion_domain<ex::set_value_t>, bad_result{});
  }
  template <class Self, class E>
  static consteval auto get_completion_signatures() {
#ifdef MULTIPLE
    return ex::completion_signatures<ex::set_value_t(int),
                                     ex::set_value_t(int, int)>{};
#else
    return ex::completion_signatures<ex::set_value_t(int)>{};
#endif
  }
};

int main() {
#if defined(MULTIPLE) || defined(BAD_RESULT)
  ex::sync_wait(leaf{});
#elif defined(NO_VALUE)
  ex::sync_wait(ex::just_stopped());
#elif defined(BAD_VARIANT)
  ex::sync_wait_with_variant(leaf{});
#else
  ex::sync_wait(ex::just(42));
  ex::sync_wait_with_variant(ex::just(42));
#endif
}
