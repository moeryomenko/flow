#include "bounded-support.hpp"
#include <initializer_list>
#include <string_view>

namespace {
using namespace test_support;
template <class R>
concept can_batch = requires(R r) { ex::batch(std::move(r), 2); };
template <class R>
concept can_window = requires(R r) { ex::window(std::move(r), 2); };
static_assert(!can_batch<std::initializer_list<int>> &&
              !can_window<std::initializer_list<int>>);
struct accept {
  using receiver_concept = ex::receiver_tag;
  std::vector<std::vector<int>> *out;
  bool *done;
  auto set_next(auto item) {
    return ex::then(std::move(item),
                    [this](auto values) { out->push_back(std::move(values)); });
  }
  void set_value() && noexcept { *done = true; }
  void set_stopped() && noexcept { std::terminate(); }
  void set_error(auto &&) && noexcept { std::terminate(); }
};
struct slow {
  using receiver_concept = ex::receiver_tag;
  completion_gate *gate;
  bool *done;
  auto set_next(auto) { return gated_process{gate, nullptr}; }
  void set_value() && noexcept { *done = true; }
  void set_stopped() && noexcept { std::terminate(); }
  void set_error(auto &&) && noexcept { std::terminate(); }
};
auto numbers(int &i) {
  return ex::from_next<int>([&i] {
    if (i == 5)
      return inline_next<int>{{}};

    return inline_next<int>{++i};
  });
}
bool compare(auto s, std::vector<std::vector<int>> expected) {
  bool done{};

  std::vector<std::vector<int>> actual;
  auto op = ex::subscribe(std::move(s), accept{&actual, &done});
  ex::start(op);

  return done && actual == expected;
}
bool prefetch() {
  bool done{};

  completion_gate gate;

  int i{};
  auto op = ex::subscribe(ex::buffer(numbers(i), 3), slow{&gate, &done});
  ex::start(op);

  if (i != 3 || gate.pending() != 1 || !gate.complete_one() || i != 4)
    return false;
  while (gate.complete_one()) {
  }

  return done && i == 5;
}
} // namespace
int main(int argc, char **argv) {
  if (argc != 2)
    return 2;

  const std::string_view id(argv[1]);

  int i{};

  if (id == "P2-05")
    return !prefetch();
  if (id == "P2-06") {
    try {
      (void)ex::batch(numbers(i), 3, true, 2 * sizeof(int));
      return 1;
    } catch (const std::length_error &) {
    }

    if (!compare(ex::batch(numbers(i), 2), {{1, 2}, {3, 4}, {5}}))
      return 1;

    i = 0;

    return !compare(ex::batch(numbers(i), 2, false), {{1, 2}, {3, 4}});
  }
  if (id == "P2-07") {
    if (!compare(ex::window(numbers(i), 3, 1, true),
                 {{1, 2, 3}, {2, 3, 4}, {3, 4, 5}, {4, 5}, {5}}))
      return 1;

    i = 0;

    return !compare(ex::window(numbers(i), 2, 3), {{1, 2}, {4, 5}});
  }

  return 2;
}
