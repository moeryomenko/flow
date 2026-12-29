#include <boost/ut.hpp>
#include <concepts>
#include <coroutine>
#include <exception>
#include <flow/execution.hpp>
#include <type_traits>
#include <utility>

namespace discovery_checks {
using namespace boost::ut;
namespace ex = flow::execution;
namespace d = ex::detail;
template <int V> struct ready {
  bool await_ready() const noexcept { return true; }
  void await_suspend(std::coroutine_handle<>) const noexcept {}
  auto await_resume() const noexcept {
    return std::integral_constant<int, V>{};
  }
};
struct mixed {
  ready<1> operator co_await() const & noexcept { return {}; }
  friend ready<2> operator co_await(mixed &&) noexcept { return {}; }
};
struct winner {
  ready<1> operator co_await() && noexcept { return {}; }
  friend ready<2> operator co_await(const winner &) noexcept { return {}; }
};
struct ambiguous {
  ready<1> operator co_await() &&;
  friend ready<2> operator co_await(ambiguous &&) { return {}; }
};
struct task {
  struct promise_type final {
    task get_return_object() noexcept { return {}; }
    std::suspend_never initial_suspend() noexcept { return {}; }
    std::suspend_never final_suspend() noexcept { return {}; }
    void return_void() noexcept {}
    void unhandled_exception() noexcept { std::terminate(); }
  };
};
struct member_template {
  template <int V = 4> ready<V> operator co_await() && { return {}; }
};
struct inherited_op : member_template {};
struct free_template {
  template <std::same_as<free_template> T>
  friend ready<5> operator co_await(T &&) {
    return {};
  }
};
template <int V> using value = std::integral_constant<int, V>;

task oracle(int &a, int &b, int &c) {
  decltype(auto) first = co_await mixed{};
  decltype(auto) second = co_await winner{};
  decltype(auto) third = co_await ready<3>{};
  static_assert(std::same_as<decltype(first), value<2>>);
  static_assert(std::same_as<decltype(second), value<1>>);
  static_assert(std::same_as<decltype(third), value<3>>);
  a = first;
  b = second;
  c = third;
}
task templates(int &a, int &b) {
  decltype(auto) first = co_await inherited_op{};
  decltype(auto) second = co_await free_template{};
  static_assert(std::same_as<decltype(first), value<4>>);
  static_assert(std::same_as<decltype(second), value<5>>);
  a = first;
  b = second;
}
template <int V> struct sink {
  using receiver_concept = ex::receiver_tag;
  int *result;
  template <std::same_as<value<V>> T> void set_value(T &&v) && noexcept {
    *result = v;
  }
  void set_error(std::exception_ptr) && noexcept { *result = -1; }
  void set_stopped() && noexcept { *result = -2; }
};

template <class X, int V> bool connects() {
  if constexpr (d::sender_to<X, sink<V>> && !d::sender_to<X, sink<0>>) {
    int result{};
    auto op = ex::connect(X{}, sink<V>{&result});
    ex::start(op);

    return result == V;
  }

  return false;
}
struct wrong final {
  ready<3> await_transform(int);
};
struct hidden final {
private:
  ready<3> await_transform(ready<3>);
};
struct deleted_base {
  ready<3> await_transform(ready<3>) = delete;
};
struct inherited final : deleted_base {};
struct invalid final {
  template <class T>
    requires(sizeof(T) == 0)
  ready<3> await_transform(T);
};
template <class X, int V> constexpr bool exact() {
  if constexpr (d::is_awaitable<X>)
    return std::same_as<d::await_result_t<X>, std::integral_constant<int, V>>;
  return false;
}
} // namespace discovery_checks
int main() {
  using namespace discovery_checks;
  "native coroutine control"_test = [] {
    int a{}, b{}, c{};
    oracle(a, b, c);
    expect(a == 2 && b == 1 && c == 3);
  };
  "P0-01 mixed resolution"_test = [] {
    expect(exact<mixed, 2>());
    expect(exact<winner, 1>());
    expect(!d::is_awaitable<ambiguous>);
    expect(connects<mixed, 2>());
    expect(connects<winner, 1>());
    expect(!d::sender_to<ambiguous, sink<1>>);
    expect(!d::sender_to<ambiguous, sink<2>>);
  };
  "P0-01 inherited and free templates"_test = [] {
    int a{}, b{};
    templates(a, b);
    expect(a == 4 && b == 5);
    expect(exact<inherited_op, 4>() && exact<free_template, 5>());
    expect(connects<inherited_op, 4>() && connects<free_template, 5>());
    expect(!d::is_awaitable<const inherited_op &>);
    expect(!d::is_awaitable<const free_template &>);
  };
  "P0-02 final promise lookup"_test = [] {
    expect(d::is_awaitable<ready<3>, task::promise_type>);
    expect(!d::is_awaitable<ready<3>, wrong>);
    expect(!d::is_awaitable<ready<3>, inherited>);
    expect(!d::is_awaitable<ready<3>, hidden>);
    expect(!d::is_awaitable<ready<3>, invalid>);
  };
}
