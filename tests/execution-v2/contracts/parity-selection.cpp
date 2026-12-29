#include "bounded-support.hpp"
#include <forward_list>
#include <string_view>

namespace {
using namespace test_support;
using invalid_predicate = decltype(ex::filter_each(
    ex::iterate(std::vector{1}), [](const char *) { return true; }));
static_assert(!ex::sequence_sender_in<invalid_predicate>);
struct terminal {
  using receiver_concept = ex::receiver_tag;
  int *status;
  std::stop_token token{};
  auto get_env() const noexcept { return root_environment(token); }
  void set_value() && noexcept { ++*status; }
  void set_error(auto &&) && noexcept { *status = -1; }
  void set_stopped() && noexcept { *status = -2; }
};
struct collect : terminal {
  std::vector<int> *values;
  auto set_next(auto item) {
    return ex::then(std::move(item), [p = values](int n) { p->push_back(n); });
  }
};
struct typed : terminal {
  template <class E> void set_error(E error) && noexcept {
    if constexpr (std::same_as<E, ex::consumption_error<int>>)
      *status = error.cause;
    else
      *status = -1;
  }
};
bool filtered_error() {
  int result{};

  auto source = ex::filter_each(ex::sequence_one(ex::just_error(42)),
                                [](auto const &...) { return true; });
  auto op =
      ex::connect(ex::ignore_all_values(std::move(source)), typed{{&result}});
  ex::start(op);

  return result == 42;
}
bool check(auto source, std::vector<int> expected) {
  int result{};

  std::vector<int> values;
  auto op = ex::subscribe(std::move(source), collect{{&result}, &values});
  ex::start(op);

  return result == 1 && values == expected;
}
bool drain(auto source) {
  int result{};
  auto op =
      ex::connect(ex::ignore_all_values(std::move(source)), terminal{&result});
  ex::start(op);

  return result == 1;
}
bool erased_drain() {
  using items = ex::item_types<decltype(ex::just()), decltype(ex::just(1)),
                               decltype(ex::just(1, 2))>;

  using terminals =
      ex::completion_signatures<ex::set_value_t(), ex::set_stopped_t(),
                                ex::set_error_t(
                                    ex::consumption_error<std::exception_ptr>),
                                ex::set_error_t(ex::consumption_error<int>)>;

  using erased = ex::any_sequence_of<items, terminals, ex::env_of_t<terminal>>;

  static_assert(ex::sequence_sender_in<erased, ex::env_of_t<terminal>> &&
                !ex::sequence_sender_in<erased, ex::env<>>);

  return drain(erased(ex::sequence_one(ex::just()))) &&
         drain(erased(ex::sequence_one(ex::just(1)))) &&
         drain(erased(ex::sequence_one(ex::just(1, 2))));
}
struct throwing_range {
  struct cursor {
    using value_type = int;
    using difference_type = std::ptrdiff_t;
    int mode, value;
    const int &operator*() const {
      if (mode == 3)
        throw 3;

      return value;
    }
    cursor &operator++() {
      if (mode == 4)
        throw 4;

      ++value;

      return *this;
    }
    cursor operator++(int) {
      auto old = *this;
      ++*this;

      return old;
    }
    bool operator==(const cursor &) const = default;
    bool operator==(std::default_sentinel_t) const { return value == 1; }
  };
  int mode;
  cursor begin() {
    if (mode == 1)
      throw 1;

    return {mode, 0};
  }
  std::default_sentinel_t end() {
    if (mode == 2)
      throw 2;

    return {};
  }
};
struct throwing_offer : terminal {
  auto set_next(auto) {
    throw 5;
    return ex::just();
  }
  void set_error(ex::consumption_error<std::exception_ptr> e) && noexcept {
    try {
      std::rethrow_exception(e.cause);
    } catch (int n) {
      *status = n;
    }
  }
};
bool exceptions() {
  for (int i = 1; i <= 5; ++i) {
    int result{};
    auto op = ex::subscribe(ex::iterate(throwing_range{i}),
                            throwing_offer{{&result}});
    ex::start(op);

    if (result != i)
      return false;
  }

  return true;
}
bool predicate_stop() {
  int result{};

  std::stop_source stop;

  std::vector<int> seen;

  auto seq = ex::filter_each(ex::sequence_one(ex::just(7)), [&](int) {
    stop.request_stop();
    return true;
  });
  auto op = ex::subscribe(std::move(seq),
                          collect{{&result, stop.get_token()}, &seen});
  ex::start(op);

  return result == -2 && seen.empty();
}
auto count(int &i, int n) {
  return ex::from_next<int>([&i, n] {
    if (i == n)
      return inline_next<int>{{}};

    return inline_next<int>{++i};
  });
}
} // namespace
int main(int argc, char **argv) {
  if (argc != 2)
    return 2;

  const std::string_view id(argv[1]);

  int i{};

  if (id == "P1-04") {
    auto source = ex::iterate(std::vector{1, 2}) |
                  ex::adapt_each([p = std::make_unique<int>(7)](auto item) {
                    return ex::let_value(std::move(item), [v = *p](int &n) {
                      return ex::just(n + v);
                    });
                  });

    return !check(std::move(source), {8, 9});
  }
  if (id == "P1-05") {
    auto s =
        count(i, 1000002) | ex::filter_each([](int v) { return v > 1000000; });

    return !(predicate_stop() && filtered_error() &&
             check(std::move(s), {1000001, 1000002}) && i == 1000002);
  }
  if (id == "P1-06") {
    if (!check(count(i, 9) | ex::take(0), {}) || i)
      return 1;
    if (!check(count(i, 9) | ex::take(2), {1, 2}) || i != 2)
      return 1;

    return !(check(count(i, 9) | ex::take_until([](int n) { return n == 4; }),
                   {3}) &&
             i == 4);
  }
  if (id == "P1-07")
    return !(erased_drain() && filtered_error() &&
             drain(ex::sequence_one(ex::just())) &&
             drain(ex::sequence_one(ex::just(1, 2))) &&
             drain(ex::empty_sequence()));
  if (id == "P1-08") {
    static_assert(
        std::same_as<ex::item_types_of_t<decltype(ex::empty_sequence())>,
                     ex::item_types<>>);

    std::stop_source stop;
    stop.request_stop();
    auto op =
        ex::subscribe(ex::empty_sequence(), terminal{&i, stop.get_token()});
    ex::start(op);

    return !(i == -2 && drain(ex::empty_sequence()));
  }
  if (id == "P1-09") {
    std::forward_list<int> values{1, 2};
    auto seq = ex::iterate(values);
    values.front() = 9;

    std::forward_list<std::unique_ptr<int>> owners;
    owners.push_front(std::make_unique<int>(5));

    return !(exceptions() && check(std::move(seq), {9, 2}) &&
             drain(ex::iterate(std::move(owners))));
  }
  if (id == "P1-13") {
    auto s = ex::sequence_one(ex::just(2)) | ex::adapt_each([](auto item) {
               return ex::continues_on(
                   ex::starts_on(ex::inline_scheduler{}, std::move(item)),
                   ex::inline_scheduler{});
             }) |
             ex::transform_each([](int n) { return n * 2; });

    return !check(std::move(s), {4});
  }

  return 2;
}
