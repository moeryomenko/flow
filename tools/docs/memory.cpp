#include <flow/memory/region.hpp>

#include <array>
#include <cstddef>

int main() {
  alignas(64) std::array<std::byte, 128> storage{};
  flow::memory::scratch_resource scratch(storage);
  auto mark = scratch.mark();

  auto *block = scratch.try_allocate(16, 8);
  if (!block)
    return 1;

  const bool early = scratch.rewind(mark);

  scratch.deallocate(block, 16, 8);
  if (early || !scratch.rewind(mark))
    return 2;

  return scratch.rewind(mark) ? 3 : 0;
}
