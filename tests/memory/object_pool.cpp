#include <flow/memory/object_pool.hpp>

#include <boost/ut.hpp>

#include <cstdint>
#include <cstdlib>
#include <stdexcept>

namespace mem = sched_flow::memory;

void check(bool condition) {
  if (!condition)
    std::abort();
}

struct bounded_resource : mem::memory_resource {
  alignas(128) std::byte storage[128]{};
  bool occupied = false;
  bool deallocations_valid = true;
  void *try_allocate(std::size_t size, std::size_t alignment,
                     mem::allocation_properties = {}) noexcept override {
    if (occupied || size > sizeof(storage) || alignment > 128)
      return nullptr;

    occupied = true;

    return storage;
  }
  void deallocate(void *pointer, std::size_t, std::size_t) noexcept override {
    deallocations_valid = deallocations_valid && pointer == storage && occupied;
    check(deallocations_valid);
    occupied = false;
  }
  bool is_equal(mem::memory_resource const &other) const noexcept override {
    return this == &other;
  }
};

struct alignas(128) item {
  bool *alive;
  explicit item(bool &state) noexcept : alive(&state) { state = true; }
  ~item() { *alive = false; }
};

struct throwing {
  throwing() { throw std::runtime_error("construction"); }
};

void verify(bool condition) {
  boost::ut::expect(condition);
  check(condition);
}

void object_pool_lifecycle() {
  bounded_resource resource;
  mem::object_pool<item> pool(resource);

  bool alive = false;
  auto *value = pool.try_create(alive);
  verify(value && alive && reinterpret_cast<std::uintptr_t>(value) % 128 == 0);
  verify(pool.try_create(alive) == nullptr);
  pool.destroy(value);

  verify(!alive && !resource.occupied);

  pool.destroy(nullptr);

  mem::object_pool<throwing> throwing_pool(resource);

  try {
    (void)throwing_pool.try_create();

    verify(false);
  } catch (std::runtime_error const &) {
    verify(!resource.occupied);
  }

  value = pool.try_create(alive);
  verify(value && alive);
  pool.destroy(value);
  verify(resource.deallocations_valid);
}

int main(int argc, const char **argv) {
  using namespace boost::ut;
  [[maybe_unused]] suite objects = [] {
    "object pool/capacity and construction failure"_test =
        object_pool_lifecycle;
  };

  return cfg<override>.run({.argc = argc, .argv = argv});
}
