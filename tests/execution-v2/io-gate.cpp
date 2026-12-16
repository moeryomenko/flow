#include "native-gates.hpp"

#include "state.hpp"

#include <utility>

namespace {

namespace sf = sched_flow;
thread_local unsigned *observed = nullptr;
thread_local std::binary_semaphore *accepted = nullptr;

} // namespace

#define IO_SUBMIT_SYMBOL                                                      \
  "_ZN10sched_flow15runtime_control6submitERKNS_14runtime_detail7io_workE"
std::optional<sf::runtime_error>
actual_submit(sf::runtime_control *,
              const sf::runtime_detail::io_work &) noexcept
    asm("__real_" IO_SUBMIT_SYMBOL);
std::optional<sf::runtime_error>
wrapped_submit(sf::runtime_control *,
               const sf::runtime_detail::io_work &) noexcept
    asm("__wrap_" IO_SUBMIT_SYMBOL);
#undef IO_SUBMIT_SYMBOL

std::optional<sf::runtime_error>
wrapped_submit(sf::runtime_control *control,
               const sf::runtime_detail::io_work &item) noexcept {
  if (observed != nullptr) {
    ++*observed;
  }

  auto result = actual_submit(control, item);
  if (!result) {
    if (auto *notification = std::exchange(accepted, nullptr)) {
      notification->release();
    }
  }

  return result;
}

namespace execution_test {

void watch_io_publications(unsigned *probe) noexcept { observed = probe; }

void watch_accepted_io_publication(
    std::binary_semaphore *notification) noexcept {
  accepted = notification;
}

io_gate::io_gate(void *runtime) noexcept : runtime_(runtime) {
  static_cast<sf::runtime_detail::state *>(runtime_)->io_mutex.lock();
}

io_gate::~io_gate() {
  static_cast<sf::runtime_detail::state *>(runtime_)->io_mutex.unlock();
}

} // namespace execution_test
