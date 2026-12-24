#include <boost/ut.hpp>

#include <array>
#include <cstdlib>
#include <flow/memory/region.hpp>
#define CHECK(x)                                                               \
  do {                                                                         \
    const bool result = static_cast<bool>(x);                                  \
    boost::ut::expect(result);                                                 \
    if (!result)                                                               \
      std::abort();                                                            \
  } while (false)
#include <cstdint>
#include <limits>
#include <thread>
#include <utility>
using sched_flow::memory::flow_resource;
using sched_flow::memory::scratch_resource;

void scratch_lifecycle() {
  alignas(64) std::array<std::byte, 128> storage{};
  scratch_resource scratch(storage), other(storage);
  auto initial = scratch.mark();
  auto *a = scratch.try_allocate(3, 1);
  auto *b = scratch.try_allocate(16, 64);
  CHECK(a && b && reinterpret_cast<std::uintptr_t>(b) % 64 == 0);
  CHECK(!scratch.reset() && !scratch.rewind(initial));
  CHECK(!scratch.try_allocate(200, 1));
  CHECK(!scratch.try_allocate(1, 3));
  CHECK(!scratch.try_allocate(std::numeric_limits<std::size_t>::max(), 1));
  scratch.deallocate(a, 3, 1);
  scratch.deallocate(b, 16, 64);
  CHECK(!other.rewind(initial));
  CHECK(scratch.rewind(initial));
  CHECK(!scratch.rewind(initial));
  CHECK(scratch.try_allocate(0, 1) == a);
  scratch.deallocate(a, 0, 1);
  CHECK(scratch.reset());
}

void retained_flow_lifecycle() {
  alignas(64) std::array<std::byte, 128> storage{};
  flow_resource flow(storage);
  auto point = flow.mark();
  auto operation = flow.retain();
  auto callback = flow.retain();
  auto *object = flow.try_allocate(8, 8);
  CHECK(object && !flow.reset());
  flow.deallocate(object, 8, 8);

  operation.reset();
  CHECK(!flow.rewind(point));
  auto moved = std::move(callback);
  CHECK(!flow.reset());
  std::thread completion(
      [token = std::move(moved)]() mutable { token.reset(); });
  completion.join();
  CHECK(flow.rewind(point));
}

int main(int argc, const char **argv) {
  using namespace boost::ut;
  [[maybe_unused]] suite region = [] {
    "region/scratch allocation and rewind"_test = scratch_lifecycle;

    "region/retained flow blocks rewind until completion"_test =
        retained_flow_lifecycle;
  };

  return cfg<override>.run({.argc = argc, .argv = argv});
}
