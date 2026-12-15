#include "native-gates.hpp"

#include "state.hpp"

namespace {

namespace sf = sched_flow;
thread_local unsigned *observed = nullptr;

} // namespace

extern "C" std::optional<sf::runtime_error>
__real__ZN10sched_flow15runtime_control6submitERKNS_14runtime_detail7io_workE(
    sf::runtime_control *, const sf::runtime_detail::io_work &) noexcept;

extern "C" std::optional<sf::runtime_error>
__wrap__ZN10sched_flow15runtime_control6submitERKNS_14runtime_detail7io_workE(
    sf::runtime_control *control,
    const sf::runtime_detail::io_work &item) noexcept {
  if (observed != nullptr) {
    ++*observed;
  }

  return __real__ZN10sched_flow15runtime_control6submitERKNS_14runtime_detail7io_workE(
      control, item);
}

namespace execution26_test {

void watch_io_publications(unsigned *probe) noexcept { observed = probe; }

io_gate::io_gate(void *runtime) noexcept : runtime_(runtime) {
  static_cast<sf::runtime_detail::state *>(runtime_)->io_mutex.lock();
}

io_gate::~io_gate() {
  static_cast<sf::runtime_detail::state *>(runtime_)->io_mutex.unlock();
}

} // namespace execution26_test
