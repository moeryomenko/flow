#include <exception>
#include <typeinfo>

namespace {

struct dependent : std::exception {};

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
