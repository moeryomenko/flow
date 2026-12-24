#include <flow/detail/native-wait.hpp>

#include <tuple>

namespace ex = flow::native_detail;

struct forwarding_key {
  explicit constexpr forwarding_key(int value) noexcept : value(value) {}

  static constexpr bool query(flow::forwarding_query_t) noexcept {
    return true;
  }

  int value;
};

struct environment {
  constexpr int query(const forwarding_key &key) const noexcept {
    return key.value;
  }
};

static_assert(flow::unstoppable_token<flow::never_stop_token>);
static_assert(ex::detail::forwarding_env{environment{}}.query(forwarding_key{
                  42}) == 42);

int main() {
  auto answer = flow::wait_detail::sync_wait(
      ex::just(21) | ex::then([](int n) noexcept { return 2 * n; }));

  return answer && std::get<0>(*answer) == 42 ? 0 : 1;
}
