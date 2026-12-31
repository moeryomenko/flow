#include "completion-fixture.hpp"

int main() {
  using namespace completion_fixture;

  exercise<value(int), ex::set_stopped_t()>(
      [](auto r) noexcept { ex::set_stopped(std::move(r)); },
      ex::let_value([](int &) { return ex::just(); }));
}
