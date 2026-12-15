#include <sched-flow/v2/execution.hpp>

#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <utility>

namespace {

std::size_t allocations;

struct receiver {
  using receiver_concept = sched_flow::v2::execution::receiver_tag;

  int *value;

  constexpr void set_value(int output) && noexcept { *value = output; }
};

auto make_work(int input) noexcept {
  namespace ex = sched_flow::v2::execution;

  return ex::just(input) |
         ex::then([](int value) noexcept { return value + 1; });
}

using state =
    sched_flow::v2::execution::connect_result_t<decltype(make_work(0)),
                                                receiver>;

} // namespace

void *operator new(std::size_t size) {
  ++allocations;

  if (void *storage = std::malloc(size == 0 ? 1 : size)) {
    return storage;
  }

  throw std::bad_alloc{};
}

void *operator new[](std::size_t size) { return ::operator new(size); }

void operator delete(void *storage) noexcept { std::free(storage); }

void operator delete(void *storage, std::size_t) noexcept {
  std::free(storage);
}

void operator delete[](void *storage) noexcept { std::free(storage); }

void operator delete[](void *storage, std::size_t) noexcept {
  std::free(storage);
}

extern "C" int execution_inline_path(int input) noexcept {
  namespace ex = sched_flow::v2::execution;

  int output = 0;
  auto operation = ex::connect(make_work(input), receiver{&output});
  ex::start(operation);

  return output;
}

int main() {
  const auto before = allocations;

  const auto output = execution_inline_path(41);

  const auto used = allocations - before;
  std::printf("allocations=%zu state_size=%zu state_alignment=%zu\n", used,
              sizeof(state), alignof(state));

  return output == 42 && used == 0 ? 0 : 1;
}
