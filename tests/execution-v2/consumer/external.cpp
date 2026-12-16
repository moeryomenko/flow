#include <sched-flow/execution.hpp>
#include <concepts>
#include <optional>
#include <tuple>
#include <variant>
#include <utility>
namespace ex = flow::execution;
struct unrelated {
  using resource_contract = int;
};
static_assert(!ex::sender<unrelated>);
struct leaf {
  using sender_concept = ex::sender_tag;
  template <class Self, class... Env>
  static consteval auto get_completion_signatures() {
    return ex::completion_signatures<ex::set_value_t(int)>{};
  }
  template <class R> struct operation {
    using operation_state_concept = ex::operation_state_tag;
    R r;
    void start() & noexcept { ex::set_value(std::move(r), 20); }
  };
  template <class R> auto connect(R r) const noexcept {
    return operation<R>{std::move(r)};
  }
};
static_assert(ex::sender<leaf>);
static_assert(ex::sender_in<leaf, ex::env<>>);
static_assert(std::same_as<ex::completion_signatures_of_t<leaf>,
                           ex::completion_signatures<ex::set_value_t(int)>>);
int main() {
  auto add = [](int x) noexcept { return x + 1; };

  auto twice = [](int x) noexcept { return x * 2; };
  auto chain = ex::then(add) | ex::then(twice);
  auto a = ex::sync_wait(leaf{} | chain);
  auto b = ex::sync_wait(ex::just(20) | chain);
  auto variant = ex::sync_wait_with_variant(leaf{} | chain);

  static_assert(std::same_as<decltype(a), std::optional<std::tuple<int>>>);

  static_assert(std::same_as<decltype(b), decltype(a)>);

  static_assert(std::same_as<decltype(variant),
                             std::optional<std::variant<std::tuple<int>>>>);

  return a && b && variant && std::get<0>(*a) == 42 && std::get<0>(*b) == 42 &&
                 std::get<0>(std::get<0>(*variant)) == 42
             ? 0
             : 1;
}
