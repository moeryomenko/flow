#include "bounded-support.hpp"
#include <boost/ut.hpp>

namespace {
namespace ex = flow::execution;
using namespace boost::ut;

struct sink {
  using receiver_concept = ex::receiver_tag;
  int &v;
  friend int pull_credits(const sink &) = delete;
  template <class I> auto set_next(I i) {
    return ex::then(std::move(i),
                    [p = &v](int x) noexcept { *p = 10 * *p + x; });
  }
  void set_value() && noexcept { v += 100; }
  void set_stopped() && noexcept { v = -1; }
  void set_error(auto &&) && noexcept { v = -2; }
};

template <class S> bool check(S seq, int n) {
  static_assert(ex::sequence_sender_in<S>);
  static_assert(ex::sequence_sender_to<S, sink>);
  int v{};
  auto op = ex::subscribe(std::move(seq), sink{v});
  if (v)
    return false;
  ex::start(op);
  return v == n + 100;
}

using bad = decltype(ex::merge_each(ex::sequence_one(ex::just(7))));
static_assert(!ex::sequence_sender_in<bad>);
using two = decltype(ex::merge_each(ex::sequence_one(ex::just(1, 2))));
static_assert(!ex::sequence_sender_in<two>);

using invalid_map = decltype(ex::flat_map(ex::sequence_one(ex::just(1)),
                                          [](int) { return 7; }));
static_assert(!ex::sequence_sender_in<invalid_map>);
using wrong_arity = decltype(ex::flat_map(
    ex::sequence_one(ex::just()), [](int) { return ex::empty_sequence(); }));
static_assert(!ex::sequence_sender_in<wrong_arity>);
using one = decltype(ex::sequence_one(ex::just(1)));
struct disconnected {
  using sender_concept = ex::sender_tag;
  using completion_signatures = ex::completion_signatures<ex::set_value_t(one)>;
};
using invalid_outer =
    decltype(ex::merge_each(ex::sequence_one(disconnected{})));
static_assert(!ex::sequence_sender_in<invalid_outer>);
struct described_only : disconnected {
  template <class, class...> static consteval auto get_completion_signatures() {
    return completion_signatures{};
  }
};
static_assert(ex::sender_in<described_only, ex::env<>>);
static_assert(!ex::sequence_sender_in<
              decltype(ex::merge_each(ex::sequence_one(described_only{})))>);

struct infallible_only {
  using sequence_sender_concept = ex::sequence_sender_tag;
  template <class>
  using item_types_for = ex::item_types<decltype(ex::just(42))>;
  template <class R>
    requires requires(R &r) {
      { ex::set_next(r, ex::just(42)) } -> std::same_as<decltype(ex::just())>;
    }
  auto subscribe(R r) && {
    return ex::subscribe(ex::sequence_one(ex::just(42)), std::move(r));
  }
};
static_assert(ex::sequence_sender_in<infallible_only>);
using merged =
    decltype(ex::merge_each(ex::sequence_one(ex::just(infallible_only{}))));
static_assert(!ex::sequence_sender_in<merged>);
struct alternatives {
  using sequence_sender_concept = ex::sequence_sender_tag;
  using other = decltype(ex::sequence_one(ex::just(1, 2)));
  template <class>
  using item_types_for =
      ex::item_types<decltype(ex::just(std::declval<one>())),
                     decltype(ex::just(std::declval<other>())),
                     decltype(ex::just(std::declval<one>()))>;
  template <class R> auto subscribe(R r) && {
    return ex::subscribe(
        ex::sequence_one(ex::just(ex::sequence_one(ex::just(1)))),
        std::move(r));
  }
};
using alternative_merge = decltype(ex::merge_each(alternatives{}));
static_assert(std::same_as<
              ex::item_types_of_t<alternative_merge>,
              ex::item_types<decltype(ex::just(1)), decltype(ex::just(1, 2))>>);
struct custom {
  using sequence_sender_concept = ex::sequence_sender_tag;
  template <class> using item_types_for = ex::item_types<decltype(ex::just(7))>;
  std::unique_ptr<int> value;
  template <class R> auto subscribe(R r) && {
    return ex::subscribe(ex::sequence_one(ex::just(*value)), std::move(r));
  }
};
} // namespace

int main() {
  "void and multiple arguments reach the mapper"_test = [] {
    expect(check(ex::flat_map(ex::sequence_one(ex::just()),
                              [] { return ex::sequence_one(ex::just(3)); }),
                 3));
    auto seq = ex::sequence_one(ex::just(2, 4)) |
               ex::flat_map([](int a, int b) {
                 return ex::sequence_one(ex::just(a + b));
               }) |
               ex::filter_each([](int n) { return n != 0; }) | ex::take(1);
    expect(check(std::move(seq), 6));
    expect(check(ex::merge_each(ex::empty_sequence()), 0));
    expect(check(ex::iterate(std::vector{7}), 7));
  };
  "flat_map owns a move-only mapper and is lazy"_test = [] {
    int calls{};
    auto seq = ex::iterate(std::vector{1, 2}) |
               ex::flat_map([p = std::make_unique<int>(2), &calls](int v) {
                 ++calls;
                 return ex::sequence_one(ex::just(v + *p));
               });
    expect(calls == 0);
    expect(check(std::move(seq), 34));
    expect(calls == 2);
  };
  "custom move-only inner via vector merge"_test = [] {
    std::vector<custom> children;
    children.push_back(custom{std::make_unique<int>(5)});
    children.push_back(custom{std::make_unique<int>(6)});
    expect(check(ex::merge(std::move(children), 2), 56));
  };
  "filter as inner sequence"_test = [] {
    auto child = ex::iterate(std::vector{1, 2, 3}) |
                 ex::filter_each([](int v) { return v != 2; });
    auto outer = ex::sequence_one(ex::just(std::move(child)));
    expect(check(std::move(outer) | ex::merge_each(2), 13));
  };
  "zero bound is rejected"_test = [] {
    expect(throws([] { (void)ex::merge_each(ex::empty_sequence(), 0); }));
  };
}
