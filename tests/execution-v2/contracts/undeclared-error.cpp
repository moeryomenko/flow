#include "completion-fixture.hpp"

int main() {
  using namespace completion_fixture;

  exercise<value(int), ex::set_error_t(long)>(
      [](auto r) noexcept { ex::set_error(std::move(r), 1L); }, ex::select<0>);
}
