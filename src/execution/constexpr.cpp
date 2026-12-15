#include <exception>
#include <execution>
#include <type_traits>
#include <typeinfo>

namespace {

struct dependent : std::exception {};

template <class Aggregate> consteval auto first(Aggregate value) {
  auto &&[... members] = value;
  return members...[0];
}

struct probe_aggregate {
  int tag;
  int data;
};

static_assert(first(probe_aggregate{42, 0}) == 42);
static_assert(std::is_execution_policy_v<
              std::remove_cvref_t<decltype(std::execution::par)>>);
static_assert(
    std::is_execution_policy_v<std::execution::parallel_unsequenced_policy>);

consteval int discover(bool absent) {
  if (absent) {
    throw dependent{};
  }

  return 42;
}

consteval bool qualify() {
  try {
    static_cast<void>(discover(true));
  } catch (const dependent &) {
    return discover(false) == 42;
  }

  return false;
}

// CMake always enables the assertion. The formatter can parse this file
// with a compiler that predates constexpr exceptions.
#if defined(SCHED_FLOW_CHECK_CONSTEXPR) || defined(__cpp_constexpr_exceptions)
static_assert(qualify());
#endif

} // namespace

int main() {
  const dependent value;
  const std::exception &erased = value;
#if defined(SCHED_FLOW_CHECK_CONSTEXPR) || defined(__cpp_constexpr_exceptions)
  return typeid(erased) == typeid(dependent) ? 0 : 1;
#else
  static_cast<void>(typeid(erased));

  return 1;
#endif
}
