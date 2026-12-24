#include <flow/execution.hpp>

#include <boost/ut.hpp>

#include <array>
#include <concepts>
#include <exception>
#include <execution>
#include <memory>
#include <tuple>
#include <utility>

namespace {

namespace ex = flow::execution;
namespace th = flow::execution;

struct count_index {
  void operator()(int index, std::array<int, 7> &counts) noexcept {
    ++counts[index];
  }
};

struct move_only {
  std::unique_ptr<int> storage;
  void operator()(int) noexcept {}
};

template <class P, class N, class F>
concept accepts_bulk = requires(P &&policy, N shape, F &&function) {
  ex::bulk(ex::just(), std::forward<P>(policy), shape,
           std::forward<F>(function));
  ex::bulk(std::forward<P>(policy), shape, std::forward<F>(function));
};

static_assert(accepts_bulk<std::execution::sequenced_policy, int, count_index>);
static_assert(
    accepts_bulk<std::execution::parallel_policy, unsigned, count_index>);
static_assert(!accepts_bulk<int, int, count_index>);
static_assert(
    !accepts_bulk<std::execution::sequenced_policy, double, count_index>);
static_assert(!accepts_bulk<std::execution::sequenced_policy, int, move_only>);

using indexed = decltype(ex::bulk(ex::just(std::array<int, 7>{}),
                                  std::execution::seq, 7, count_index{}));
static_assert(std::same_as<ex::tag_of_t<indexed>, ex::bulk_t>);
static_assert(std::same_as<ex::tag_of_t<decltype(ex::transform_sender(
                               std::declval<indexed>(), ex::env<>{}))>,
                           ex::bulk_chunked_t>);
static_assert(std::same_as<
              ex::completion_signatures_of_t<indexed, ex::env<>>,
              ex::completion_signatures<ex::set_value_t(std::array<int, 7>)>>);
using malformed = decltype(ex::bulk_unchunked(ex::just(), std::execution::seq,
                                              3, count_index{}));
static_assert(!ex::sender_in<malformed, ex::env<>>);

template <class Policy> bool coverage(const Policy &policy) {
  constexpr std::array<int, 7> expected{1, 1, 1, 1, 1, 1, 1};
  auto increment = ex::bulk(policy, 7, count_index{});
  auto first = th::sync_wait(ex::just(std::array<int, 7>{}) | increment);
  auto second = th::sync_wait(ex::just(std::array<int, 7>{}) |
                              ex::bulk_unchunked(policy, 7, count_index{}));
  auto third = th::sync_wait(
      ex::bulk_chunked(ex::just(std::array<int, 7>{}), policy, 7,
                       [](int begin, int end, auto &counts) noexcept {
                         for (auto index = begin; index < end; ++index) {
                           ++counts[index];
                         }
                       }));

  return first && second && third && std::get<0>(*first) == expected &&
         std::get<0>(*second) == expected && std::get<0>(*third) == expected;
}

bool zero_work_and_move_only() {
  unsigned calls = 0;
  auto zero =
      th::sync_wait(ex::bulk_chunked(ex::just(), std::execution::seq, 0,
                                     [&calls](int, int) noexcept { ++calls; }));
  auto moved = th::sync_wait(ex::bulk_unchunked(
      ex::just(std::make_unique<int>(40)), std::execution::seq, true,
      [&calls](bool index, std::unique_ptr<int> &value) noexcept {
        calls += index ? 100 : 1;
        *value += 2;
      }));

  return zero && moved && calls == 1 && *std::get<0>(*moved) == 42;
}

bool dispositions() {
  unsigned calls = 0;
  auto throwing = [&calls](int index) {
    ++calls;

    if (index == 2) {
      throw 42;
    }
  };
  auto work = ex::bulk(ex::just(), std::execution::seq, 7, throwing);

  static_assert(
      std::same_as<
          ex::completion_signatures_of_t<decltype(work), ex::env<>>,
          ex::completion_signatures<ex::set_value_t(),
                                    ex::set_error_t(std::exception_ptr)>>);

  auto caught = th::sync_wait(std::move(work) |
                              ex::upon_error([](std::exception_ptr error) {
                                try {
                                  std::rethrow_exception(error);
                                } catch (int value) {
                                  if (value == 42) {
                                    return;
                                  }

                                  throw;
                                }
                              }));
  auto stopped = th::sync_wait(
      ex::bulk(ex::just_stopped(), std::execution::seq, 7, throwing) |
      ex::upon_stopped([]() noexcept {}));
  auto forwarded =
      th::sync_wait(ex::bulk_chunked(ex::just_error(42), std::execution::seq, 7,
                                     [&calls](int, int) noexcept { ++calls; }) |
                    ex::upon_error([](int value) noexcept { return value; }));

  return caught && stopped && forwarded && std::get<0>(*forwarded) == 42 &&
         calls == 3;
}

} // namespace

int main() {
  using namespace boost::ut;

  "seq"_test = [] { expect(coverage(std::execution::seq)); };

  "par"_test = [] { expect(coverage(std::execution::par)); };

  "unseq"_test = [] { expect(coverage(std::execution::unseq)); };

  "par_unseq"_test = [] { expect(coverage(std::execution::par_unseq)); };

  "zero_work_and_move_only"_test = [] { expect(zero_work_and_move_only()); };

  "dispositions"_test = [] { expect(dispositions()); };
  return cfg<override>.run();
}
