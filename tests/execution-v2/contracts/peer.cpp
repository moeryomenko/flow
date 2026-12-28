#include <flow/execution/extensions.hpp>

void return_permit(flow::execution::async_semaphore::permit token) noexcept {
  token.reset();
}
