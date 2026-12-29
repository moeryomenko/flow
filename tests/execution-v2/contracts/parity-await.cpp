#include <coroutine>
#include <flow/execution.hpp>
#include <string_view>

namespace native_probe {
namespace d = flow::execution::detail;
template <int I> struct ready {
  bool await_ready() const noexcept { return true; }
  void await_suspend(std::coroutine_handle<>) const noexcept {}
  auto await_resume() const noexcept {
    return std::integral_constant<int, I>{};
  }
};
struct member {
  ready<1> operator co_await() && noexcept { return {}; }
  friend ready<2> operator co_await(const member &) { return {}; }
};
struct adl {
  ready<1> operator co_await() const & { return {}; }
  friend ready<2> operator co_await(adl &&) noexcept { return {}; }
};
struct tie {
  ready<1> operator co_await() &&;
  friend ready<2> operator co_await(tie &&) { return {}; }
};
struct job {
  struct promise_type final {
    job get_return_object() noexcept { return {}; }
    std::suspend_never initial_suspend() noexcept { return {}; }
    std::suspend_never final_suspend() noexcept { return {}; }
    void return_void() noexcept {}
    void unhandled_exception() noexcept { std::terminate(); }
  };
};
struct absent final {};
struct inaccessible final {
private:
  ready<3> await_transform(ready<3>);
};
struct blocked final {
  ready<3> await_transform(ready<3>) = delete;
};
union plain {
  int i;
};
struct base {
  virtual ~base() = default;
};
struct sealed final : base {
  ~sealed() final = default;
};
template <class T, int I> constexpr bool exact() {
  if constexpr (d::is_awaitable<T>)
    return std::same_as<d::await_result_t<T>, std::integral_constant<int, I>>;

  return false;
}
job literal(int &m, int &a, int &p) {
  m = co_await member{};
  a = co_await adl{};
  p = co_await ready<3>{};
}
} // namespace native_probe
int main(int argc, char **argv) {
  using namespace native_probe;

  if (argc != 2)
    return 2;

  const std::string_view id(argv[1]);

  int m{}, a{}, p{};

  literal(m, a, p);
  if (id == "P0-01")
    return !(m == 1 && a == 2 && exact<member, 1>() && exact<adl, 2>() &&
             !d::is_awaitable<tie>);
  if (id == "P0-02")
    return !(p == 3 && !d::is_awaitable<ready<3>, inaccessible> &&
             !d::is_awaitable<ready<3>, blocked> &&
             d::is_awaitable<ready<3>, absent> &&
             d::is_awaitable<ready<3>, job::promise_type> &&
             d::is_awaitable<ready<3>, plain> &&
             d::is_awaitable<ready<3>, sealed>);

  return 2;
}
