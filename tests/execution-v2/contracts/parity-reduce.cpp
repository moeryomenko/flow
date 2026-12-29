#include "bounded-support.hpp"
#include <array>
#include <string_view>
namespace {
using namespace test_support;
struct receiver {
  using receiver_concept = ex::receiver_tag;
  int *result;
  void set_value(std::unique_ptr<int> p) && noexcept { *result = *p; }
  void set_error(auto &&) && noexcept { std::terminate(); }
  void set_stopped() && noexcept { std::terminate(); }
};
bool reduction(bool empty) {
  std::array<completion_gate, 3> gates;

  int result = -1;

  auto work = ex::bounded_reduce(
      ex::iterate(empty ? std::vector<int>{} : std::vector{1, 2, 3}),
      [&](int &, std::size_t i) { return gated_process{&gates[i], nullptr}; },
      std::make_unique<int>(4),
      [](auto &acc, int &value, std::size_t) noexcept {
        *acc = *acc * 10 + value;
      },
      3);
  auto op = ex::connect(std::move(work), receiver{&result});
  ex::start(op);

  if (empty)
    return result == 4;

  return gates[2].complete_one() && gates[1].complete_one() && result == -1 &&
         gates[0].complete_one() && result == 4123;
}
bool transform() {
  observation out;

  int sum{};
  auto work = ex::bounded_transform(
      ex::iterate(std::vector{1, 2, 3}),
      [](int &v) { return ex::just(std::make_unique<int>(v * 3)); },
      [&](auto &v, std::size_t) {
        sum += *v;
        return inline_process{};
      },
      std::size_t{2});
  auto op = ex::connect(std::move(work), sink{&out, {}});
  ex::start(op);

  return out.report.completed == 3 && sum == 18;
}
} // namespace
int main(int argc, char **argv) {
  if (argc != 2)
    return 2;

  const std::string_view id(argv[1]);
  if (id == "P2-01")
    return !transform();
  if (id == "P2-02")
    return !(reduction(false) && reduction(true));

  return 2;
}
