#include <sched-flow/execution.hpp>
namespace ex = flow::execution;
struct probe_receiver {
  using receiver_concept = ex::receiver_tag;
  constexpr ex::env<> get_env() const noexcept { return ex::env<>{}; }
};
struct incomplete;
using incomplete_receiver =
    ex::detail::let_predecessor_receiver<incomplete, probe_receiver, ex::env<>>;
static_assert(requires(const incomplete_receiver &r) { ex::get_env(r); });
constexpr bool check() {
  ex::detail::let_receiver_storage<probe_receiver> s{probe_receiver{}};
  incomplete_receiver r{&s};
  auto e = r.get_env();
  (void)e;

  return true;
}
static_assert(check());

int main() { return 0; }
