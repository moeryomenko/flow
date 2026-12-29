#include "bounded-support.hpp"
#include <array>
#include <boost/ut.hpp>
#include <forward_list>
#include <ranges>

using namespace boost::ut;
using namespace test_support;

struct terminal {
  using receiver_concept = ex::receiver_tag;
  int *result;
  void set_value() && noexcept { *result = 1; }
  void set_stopped() && noexcept { *result = -1; }
  template <class E> void set_error(E &&) && noexcept { *result = -2; }
};
struct ack : terminal {
  template <class S> auto set_next(S item) {
    return ex::then(std::move(item), [](int) noexcept {});
  }
};
struct invalid : terminal {
  auto set_next(auto) { return ex::just(7); }
};
struct stop_ack : terminal {
  auto set_next(auto) { return ex::just_stopped(); }
};
struct fail_ack : terminal {
  auto set_next(auto) { return ex::just_error(47); }
};
struct arbitrary {
  using sequence_sender_concept = ex::sequence_sender_tag;
  template <class E>
  using item_types_for = ex::item_types<decltype(ex::just(8))>;
  template <class R> auto subscribe(R r) && {
    return ex::subscribe(ex::sequence_one(ex::just(8)), std::move(r));
  }
};
struct tag_only {
  using sequence_sender_concept = ex::sequence_sender_tag;
};
struct bad_items : tag_only {
  template <class> using item_types_for = ex::item_types<int>;
};
using ints = decltype(ex::iterate(std::vector<int>{}));
using mapped = decltype(ex::transform_each(
    std::declval<ints>(), [](int i) noexcept { return i + 1; }));
static_assert(ex::sequence_sender_in<ints> && ex::sequence_sender_in<mapped>);
static_assert(ex::sequence_sender_in<arbitrary>);
static_assert(!ex::sequence_sender_in<tag_only> &&
              !ex::sequence_sender_in<bad_items>);
static_assert(std::same_as<ex::item_types_of_t<ints>,
                           ex::item_types<decltype(ex::just(1))>>);
static_assert(std::same_as<decltype(ex::get_item_types.operator()<ints>()),
                           ex::item_types_of_t<ints>>);
static_assert(ex::sequence_receiver_of<ack, ex::item_types_of_t<ints>>);
static_assert(!ex::sequence_receiver_of<invalid, ex::item_types_of_t<ints>>);
static_assert(ex::sequence_sender_to<mapped, ack>);
static_assert(!ex::sequence_sender_to<ints, invalid>);

int main() {
  "only-error and only-stop ACKs work on both paths"_test = [] {
    auto check = [](auto s, auto receiver, int expected) {
      int result = 0;
      receiver.result = &result;
      auto op = ex::subscribe(std::move(s), std::move(receiver));
      ex::start(op);
      expect(result == expected);
    };
    check(ex::sequence_one(ex::just(1)), stop_ack{}, -1);
    check(ex::iterate(std::vector{1}), stop_ack{}, -1);
    check(ex::sequence_one(ex::just(1)), fail_ack{}, -2);
    check(ex::iterate(std::vector{1}), fail_ack{}, -2);
  };
  "adapt_each composes sender work on a custom source"_test = [] {
    int sum = 0;
    observation out;
    auto seq = ex::adapt_each(arbitrary{}, [](auto item) {
      return ex::let_value(std::move(item),
                           [](int &x) { return ex::just(x + 4); });
    });
    static_assert(ex::sequence_sender_in<decltype(seq)>);
    auto s = ex::bounded_consume(
        std::move(seq),
        [&](int &x, std::size_t) {
          sum += x;
          return inline_process{};
        },
        3u);
    auto op = ex::connect(std::move(s), sink{&out, {}});
    expect(!sum);
    ex::start(op);
    expect(sum == 12 && out.report.completed == 1u &&
           out.report.peak_occupied == 1u);
  };
  "push offer keeps the value alive through delayed acknowledgement"_test = [] {
    int *ptr = nullptr;
    completion_gate gate;
    observation out;
    auto s = ex::bounded_consume(
        arbitrary{},
        [&](int &x, std::size_t) {
          ptr = &x;
          return gated_process{&gate, nullptr};
        },
        5u);
    auto op = ex::connect(std::move(s), sink{&out, {}});
    ex::start(op);
    expect(ptr && *ptr == 8 && gate.pending() == 1u && !out.terminals);
    expect(gate.complete_one());
    expect(out.terminals == 1 && out.report.completed == 1u);
  };
  "empty sequence drains with zero values"_test = [] {
    int status = 0;
    auto op = ex::connect(ex::ignore_all_values(ex::empty_sequence<int>()),
                          terminal{&status});
    ex::start(op);
    expect(status == 1);
  };
}
