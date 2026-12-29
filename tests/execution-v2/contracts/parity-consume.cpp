#include "bounded-support.hpp"
#include <string_view>
namespace {
using namespace test_support;
struct terminal {
  using receiver_concept = ex::receiver_tag;
  int *error;
  void set_value(ex::consumption_report) && noexcept { std::terminate(); }
  void set_stopped() && noexcept { std::terminate(); }
  template <class E> void set_error(E e) && noexcept {
    if constexpr (std::same_as<E, ex::consumption_error<int>>)
      if (e.index == 0)
        *error = e.cause;
  }
};
bool credits() {
  completion_gate gate;

  observation out;

  auto adapt = [](auto item) { return item; };
  auto source = ex::iterate(std::vector{1, 2}) | ex::adapt_each(adapt) |
                ex::adapt_each(adapt);
  auto work = ex::bounded_consume(
      std::move(source),
      [&](int &, std::size_t) { return gated_process{&gate, nullptr}; },
      std::size_t{2});
  auto operation = ex::connect(std::move(work), sink{&out, {}});
  ex::start(operation);

  auto occupied = gate.pending();
  while (gate.complete_one()) {
  }

  return occupied == 2 && out.terminals == 1 && out.report.completed == 2;
}
bool adapted() {
  ex::async_semaphore pool(2);

  completion_gate gate;

  observation result;

  int pulls{}, total{};
  auto source = ex::from_next<int>(ex::admit_with(pool, [&] {
    if (pulls == 4)
      return inline_next<int>{{}};

    return inline_next<int>{++pulls};
  }));
  auto seq = ex::adapt_each(std::move(source), [](auto item) {
    return ex::let_value(std::move(item),
                         [](int &v) { return ex::just(v, v + 1); });
  });
  auto s = ex::bounded_consume(
      std::move(seq),
      [&](int &a, int &b, std::size_t) {
        total += a + b;
        return gated_process{&gate, nullptr};
      },
      ex::consumption_limits{3, 3, 1});
  auto op = ex::connect(std::move(s), sink{&result, {}});
  ex::start(op);

  if (pulls != 2 || total != 8 || gate.pending() != 2)
    return false;
  while (gate.complete_one()) {
  }

  return pulls == 4 && total == 24 && result.report.completed == 4 &&
         result.terminals == 1;
}
} // namespace
int main(int argc, char **argv) {
  if (argc != 2 || std::string_view(argv[1]) != "P1-12")
    return 2;

  int error{};

  auto work = ex::bounded_consume(
      ex::sequence_one(ex::just(2, 3)),
      [](int &a, int &b, std::size_t) { return ex::just_error(a + b); }, 2);
  auto op = ex::connect(std::move(work), terminal{&error});
  ex::start(op);

  return !(error == 5 && adapted() && credits());
}
