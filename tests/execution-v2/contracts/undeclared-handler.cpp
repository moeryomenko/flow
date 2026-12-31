#include "completion-fixture.hpp"

int main() {
  using namespace completion_fixture;

  exercise<value(int), value(int, int)>(
      [](auto r) noexcept { ex::set_value(std::move(r), 1, 2); },
      ex::let_value([](auto &...) { return ex::just(); }));
}
