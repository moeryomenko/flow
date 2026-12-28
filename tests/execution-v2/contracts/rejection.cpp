#include <flow/execution/extensions.hpp>

namespace ex = flow::execution;

struct malformed {
  using sender_concept = ex::sender_tag;
  template <class Self, class... E>
  static consteval int get_completion_signatures() {
    return 7;
  }
};

struct receiver {
  using receiver_concept = ex::receiver_tag;
  void set_value(int) && noexcept {}
};

struct invalid_domain {
  void transform_sender(ex::start_t, auto &&, const auto &) const noexcept {}
};

int main() {
  ex::async_semaphore semaphore(1);
#if defined(FALSE_PLACEMENT)
  ex::get_completion_scheduler<ex::set_value_t>(
      ex::get_env(ex::async_acquire(semaphore)), ex::env<>{});
#elif defined(INCOMPATIBLE_RECEIVER)
  ex::connect(ex::async_acquire(semaphore), receiver{});
#elif defined(INVALID_SIGNATURE)
  using rejected = ex::completion_signatures_of_t<malformed, ex::env<>>;
#elif defined(INVALID_SELECTED)
  ex::transform_sender(ex::just(1), ex::prop{ex::get_domain, invalid_domain{}});
#elif defined(RETURN_MISMATCH)
  using bad = decltype(ex::let_value(ex::just(), [] { return 1; }));
  using rejected = ex::completion_signatures_of_t<bad, ex::env<>>;
#else
  auto op = ex::connect(ex::just(1), receiver{});
  ex::start(op);

  semaphore.close();
#endif
}
