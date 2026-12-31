#include "completion-fixture.hpp"

int main() {
  using namespace completion_fixture;

  exercise<value(const int &), value(int &)>(
      [](auto r) noexcept {
        int n = 7;
        ex::set_value(std::move(r), n);
      },
      ex::then([](auto &) noexcept {}));
}
