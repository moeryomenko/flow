#pragma once

#include <cstddef>

struct inline_cost {
  int output;
  std::size_t allocations;
};

inline_cost measure_inline_cost() noexcept;
