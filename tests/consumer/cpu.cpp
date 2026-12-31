#include <flow/cpu.hpp>
#include <flow/cpu/adaptive.hpp>
#include <flow/cpu/primitives.hpp>

#include <concepts>
#include <cstdio>
#include <optional>

namespace cpu = flow::cpu;
namespace ex = flow::native_detail;

struct observation {
  unsigned deliveries{};
  std::optional<cpu::dispatch_error> error;
};

template <class Error> struct receiver {
  using receiver_concept = ex::receiver_t;
  observation *outcome;

  auto get_env() const noexcept { return ex::empty_env{}; }
  void set_value() && noexcept { ++outcome->deliveries; }
  void set_stopped() && noexcept { ++outcome->deliveries; }
  void set_error(Error error) && noexcept {
    ++outcome->deliveries;
    outcome->error = error;
  }
};

template <class Error>
bool rejects_wrong_pool(cpu::vector_scheduler scheduler,
                        cpu::kernel_handle kernel) {
  using sender = decltype(cpu::dispatch(scheduler, kernel, {}));

  using error_signature = ex::set_error_t(cpu::dispatch_error);

  using signatures =
      ex::completion_signatures<ex::set_value_t(), ex::set_stopped_t(),
                                error_signature>;

  using discovered = ex::completion_signatures_of_t<sender>;

  static_assert(std::same_as<discovered, signatures>);

  static_assert(ex::receiver_of<receiver<Error>, signatures>);

  observation outcome;
  auto operation = ex::connect(cpu::dispatch(scheduler, kernel, {}),
                               receiver<Error>{&outcome});
  ex::start(operation);

  return outcome.deliveries == 1 &&
         outcome.error == cpu::dispatch_error::wrong_pool;
}

int main() {
  static_assert(cpu::simd::mask<8>{0x95}.rank(5) == 3);

  ex::fixed_thread_pool other(1, 1);
  const auto scheduler = other.get_vector_scheduler();

  constexpr cpu::probe_policy policy{4, 2, 5, 32, 2};

  static_assert(policy.valid());

  static_assert(cpu::probe_selector{64, 16, policy}.sampling());

  static_assert(!cpu::probe_selector{64, 16, {.min_wins = 4}}.sampling());

  constexpr cpu::probe_selector strategy{8, 8};

  static_assert(strategy.current() == cpu::probe_mode::fixed);

  auto pair = cpu::register_probe_pair(scheduler, 16, 4);
  if (pair || pair.error() != cpu::kernel_error::unsupported)
    return 1;

  const auto unsupported = cpu::register_kernel(scheduler, {});
  if (unsupported || unsupported.error() != cpu::kernel_error::unsupported)
    return 1;

  auto const sum = cpu::register_kernel(
      scheduler, {.kind = cpu::kernel_kind::positive_square_sum_i32});
  if (sum || sum.error() != cpu::kernel_error::unsupported)
    return 1;

#if defined(__linux__) && defined(__x86_64__)
  ex::fixed_thread_pool pool(1, 1, ex::fixed_pool_placement::pinned_vector);
#else
  ex::fixed_thread_pool pool(1, 1);
#endif

  auto kernel = cpu::register_kernel(pool.get_vector_scheduler(), {});
  if (!kernel)
    return kernel.error() != cpu::kernel_error::unsupported;

  using error = cpu::dispatch_error;

  if (!rejects_wrong_pool<error &&>(scheduler, *kernel) ||
      !rejects_wrong_pool<error>(scheduler, *kernel) ||
      !rejects_wrong_pool<const error &>(scheduler, *kernel))
    return 1;

  std::puts("wrong_pool delivered once for each receiver form");

  return 0;
}
