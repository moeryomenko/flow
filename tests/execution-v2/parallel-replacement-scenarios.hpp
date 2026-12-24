#pragma once

#include <span>
#include <string_view>

namespace flow::test::parallel_replacement {

struct scenario {
  std::string_view name;
  bool (*invoke)();
  bool check_retirement;
};

std::span<const scenario> cases() noexcept;
bool retired() noexcept;
int missing_backend();
} // namespace flow::test::parallel_replacement
