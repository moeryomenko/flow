#include "completion-fixture.hpp"

int main() {
  using namespace completion_fixture;

  exercise<value(int), value(long)>(
      [](auto r) noexcept { ex::set_value(std::move(r), 1L); }, ex::select<0>);
}
