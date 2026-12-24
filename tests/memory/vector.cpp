#include <boost/ut.hpp>
#include <flow/memory/vector.hpp>

#include <array>
#include <cstdint>

namespace {
namespace mem = sched_flow::memory;
using namespace boost::ut;

void check_vector_alignment(std::size_t alignment) {
  alignas(64) std::array<std::byte, 128> bytes{};

  mem::root_account root;
  expect(fatal(root.configure(128, 16, 1).has_value()));
  mem::arena arena(root);

  mem::reclamation_domain domain;
  expect(fatal(domain.start({.capacity = 128, .max_arenas = 1}).has_value()));

  auto ready =
      domain.prepare(arena,
                     {.bytes = 128,
                      .alignment = 64,
                      .huge_pages = mem::arena_huge_pages::prefer_transparent,
                      .strict = false},
                     bytes);
  expect(fatal(ready.has_value()));
  expect(ready->huge_pages.status == mem::arena_step_status::unsupported);
  mem::vector_resource vectors(arena, ready->generation);
  expect(!vectors.try_acquire(0, alignment));
  expect(!vectors.try_acquire(1, 3));
  expect(!vectors.try_acquire(129, alignment));
  expect(!vectors.try_acquire(1, 128));

  auto buffer = vectors.try_acquire(128, alignment);

  expect(fatal(buffer.has_value()));

  auto address = reinterpret_cast<std::uintptr_t>(buffer->bytes().data());

  expect(eq(address % alignment, std::uintptr_t{}));
  expect(!vectors.try_acquire(1, alignment));

  buffer->reset();

  auto reused = vectors.try_acquire(1, alignment);

  expect(fatal(reused.has_value()));
  expect(eq(reinterpret_cast<std::uintptr_t>(reused->bytes().data()), address));
  reused->reset();

  expect(arena.detach_returns());

  expect(eq(domain.reclaim(), std::size_t{1}));
  expect(domain.finish().has_value());
}
} // namespace

int main() {
  "vector backing storage is reusable at 32-byte alignment"_test = [] {
    check_vector_alignment(32);
  };

  "vector backing storage is reusable at 64-byte alignment"_test = [] {
    check_vector_alignment(64);
  };

  return cfg<override>.run();
}
