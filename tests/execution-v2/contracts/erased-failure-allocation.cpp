#include <cstddef>
#include <cstdlib>
#include <limits>
#include <new>

#ifdef _MSC_VER
#include <malloc.h>
#endif

namespace lifetime {
void check_request(std::size_t bytes, std::size_t alignment);
} // namespace lifetime

void *operator new(std::size_t size) {
  lifetime::check_request(size, 0);
  if (void *memory = std::malloc(size ? size : 1))
    return memory;

  throw std::bad_alloc{};
}

void *operator new(std::size_t size, std::align_val_t align) {
  const auto alignment = static_cast<std::size_t>(align);

  lifetime::check_request(size, alignment);
  if (!size)
    size = 1;
#ifdef _MSC_VER
  if (void *memory = _aligned_malloc(size, alignment))
    return memory;
#else
  // aligned_alloc requires a whole number of aligned blocks.
  const auto padding = (alignment - size % alignment) % alignment;
  if (size <= std::numeric_limits<std::size_t>::max() - padding) {
    if (void *memory = std::aligned_alloc(alignment, size + padding))
      return memory;
  }
#endif
  throw std::bad_alloc{};
}

void operator delete(void *memory) noexcept { std::free(memory); }
void operator delete(void *memory, std::size_t) noexcept { std::free(memory); }

void operator delete(void *memory, std::align_val_t) noexcept {
#ifdef _MSC_VER
  _aligned_free(memory);
#else
  std::free(memory);
#endif
}

void operator delete(void *memory, std::size_t,
                     std::align_val_t align) noexcept {
  ::operator delete(memory, align);
}
