#include <boost/ut.hpp>
#include <flow/execution.hpp>
#include <optional>
#include <tuple>
#include <type_traits>
#include <utility>

#if defined(EXPECT_CXX23)
static_assert(__cplusplus >= 202100L && __cplusplus <= 202302L,
              "Consumer silently upgraded from C++23");
#elif defined(EXPECT_CXX26)
static_assert(__cplusplus > 202302L, "Expected C++26 mode");
#else
#error "Specify the expected language mode"
#endif

namespace ex = flow::execution;
using Read = decltype(ex::read_env(ex::get_stop_token));
static_assert(ex::dependent_sender<Read>);
static_assert(!ex::sender_in<Read>);
static_assert(ex::sender_in<Read, ex::env<>>);
static_assert(sched_flow::unstoppable_token<sched_flow::never_stop_token>);
static_assert(!sched_flow::unstoppable_token<sched_flow::inplace_stop_token>);
static_assert(
    std::same_as<ex::completion_signatures_of_t<decltype(ex::just(7))>,
                 ex::completion_signatures<ex::set_value_t(int)>>);

int main() {
  using namespace boost::ut;

  "profile transforms a value"_test = [] {
    auto sender = ex::just(21) | ex::then([](int v) noexcept { return v * 2; });
    auto result = ex::sync_wait(std::move(sender));

    expect(fatal(result.has_value()));
    expect(eq(std::get<0>(*result), 42));
  };

  "profile handles stopped completion"_test = [] {
    auto result =
        ex::sync_wait(ex::just_stopped() | ex::upon_stopped([] { return 7; }));

    expect(result == std::optional{std::tuple{7}});
  };

  "profile propagates exceptions"_test = [] {
    auto sender = ex::just(0) | ex::then([](int) -> int { throw 33; });
    bool caught = false;

    try {
      (void)ex::sync_wait(std::move(sender));
    } catch (int value) {
      caught = true;
      expect(eq(value, 33));
    }

    expect(caught);
  };

  return cfg<override>.run();
}
