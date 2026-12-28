#include <boost/ut.hpp>
#include <concepts>
#include <coroutine>
#include <flow/detail/execution/await-transform-discovery.hpp>
#include <flow/execution.hpp>

using namespace boost::ut;
namespace ex = flow::execution;
namespace d = ex::detail;

struct operand {
  bool await_ready() const noexcept { return true; }
  void await_suspend(std::coroutine_handle<>) const noexcept {}
  int await_resume() const noexcept { return 7; }
};
struct empty {};
struct hidden {
private:
  operand await_transform(operand);
};
struct deleted {
  operand await_transform(operand) = delete;
};
struct inherited : deleted {};
struct wrong {
  operand await_transform(long);
};
struct overloaded {
  operand await_transform(long);
  operand await_transform(double);
};
struct limited {
  template <std::integral T> operand await_transform(T);
};
struct callable {
  struct fn {
    operand &operator()(operand &x) const noexcept { return x; }
  } await_transform;
};
struct valid final {
  operand &await_transform(operand &x) & noexcept { return x; }
  operand &&await_transform(operand &&x) & { return std::move(x); }
};
struct blocked final : deleted {};
struct private_final final : hidden {};
struct unknown final {};
struct plain final {};
struct incomplete;
struct left {
  operand await_transform(operand);
};
struct right {
  operand await_transform(operand);
};
struct ambiguous : left, right {};
struct selected : left, right {
  using left::await_transform;
};
struct shadow : left {
  operand await_transform(float);
};
struct inaccessible : private left {};
struct virtual_base {
  virtual ~virtual_base() = default;
};
struct sealed_destructor final : virtual_base {
  ~sealed_destructor() final = default;
};
struct virtual_valid : virtual_base, left {};
union plain_union {
  int i;
};
union callable_union {
  operand await_transform(operand);
};
struct invalid_result final {
  int await_transform(operand);
};
union opaque {
  int i;
};
template <>
inline constexpr bool ex::promise_without_await_transform<plain> = true;

template <>
inline constexpr bool ex::promise_without_await_transform<plain_union> = true;
template <>
inline constexpr bool ex::promise_without_await_transform<virtual_base> = true;

template <class P, class T = operand>
concept found = requires(P &p, T &&x) {
  d::await_transform_operand(p, std::forward<T>(x));
};
static_assert(found<empty> && found<valid> && found<plain>);
static_assert(!found<unknown> && !found<opaque>);
static_assert(!found<deleted> && !found<wrong> && !found<hidden>);
static_assert(!found<inherited> && !found<overloaded> && !found<limited>);
static_assert(!found<blocked> && !found<private_final>);
static_assert(found<callable, operand &> && !found<callable>);
static_assert(found<invalid_result>);
static_assert(
    std::same_as<decltype(d::await_transform_operand(
                     std::declval<valid &>(), std::declval<operand &&>())),
                 operand &&>);
static_assert(d::is_awaitable<operand>);
static_assert(d::is_awaitable<operand, empty> &&
              d::is_awaitable<operand, plain>);
static_assert(!d::is_awaitable<operand, invalid_result>);
static_assert(!d::is_awaitable<operand, blocked> &&
              !d::is_awaitable<operand, wrong>);
static_assert(!d::is_awaitable<operand, private_final> &&
              !d::is_awaitable<operand, unknown>);
static_assert(std::same_as<d::await_result_t<operand, valid>, int>);

static_assert(!found<incomplete> && !found<ambiguous> && !found<inaccessible>);
static_assert(!found<shadow> && found<selected> && found<left>);
static_assert(found<virtual_valid> && found<virtual_base> &&
              !found<sealed_destructor>);
static_assert(found<plain_union> && found<callable_union>);
static_assert(std::same_as<d::await_result_t<operand, selected>, int>);
static_assert(std::same_as<d::await_result_t<operand &, callable>, int>);
static_assert(
    std::same_as<decltype(d::await_transform_operand(
                     std::declval<empty &>(), std::declval<const operand &>())),
                 const operand &>);

struct adapted {
  template <class P> operand as_awaitable(P &) && noexcept { return {}; }
};
struct result_receiver {
  using receiver_concept = ex::receiver_tag;
  int *result;
  void set_value(int x) && noexcept { *result = x; }
  void set_error(std::exception_ptr) && noexcept { std::terminate(); }
  void set_stopped() && noexcept { std::terminate(); }
};
static_assert(d::sender_to<operand, result_receiver>);
static_assert(d::sender_to<adapted, result_receiver>);
static_assert(
    std::same_as<d::await_result_t<adapted, d::env_promise<ex::env<>>>, int>);

int main() {
  "connect uses both direct and adapted awaitables"_test = [] {
    int value{};
    auto direct = ex::connect(operand{}, result_receiver{&value});
    ex::start(direct);
    expect(value == 7);
    value = 0;
    auto via_member = ex::connect(adapted{}, result_receiver{&value});
    ex::start(via_member);
    expect(value == 7);
  };
  "reference category and exception specification"_test = [] {
    valid p;
    operand x;
    static_assert(noexcept(d::await_transform_operand(p, x)));
    static_assert(!noexcept(d::await_transform_operand(p, std::move(x))));
    expect(&d::await_transform_operand(p, x) == &x);
    plain q;
    expect(&d::await_transform_operand(q, x) == &x);
    callable c;
    expect(&d::await_transform_operand(c, x) == &x);
  };
}
