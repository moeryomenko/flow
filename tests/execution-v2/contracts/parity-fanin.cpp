#include "bounded-support.hpp"
#include <atomic>
#include <exception>
#include <stop_token>
#include <string_view>
namespace {
using namespace test_support;
struct accept {
  using receiver_concept = ex::receiver_tag;
  int *sum;
  auto set_next(auto item) {
    return ex::then(std::move(item), [p = sum](int n) noexcept { *p += n; });
  }
  void set_value() && noexcept { ++*sum; }
  void set_error(auto &&) && noexcept { *sum = -1; }
  void set_stopped() && noexcept { *sum = -2; }
};
auto children() {
  using S = decltype(ex::iterate(std::vector<int>{}));

  std::vector<S> sources;
  for (int n : {1, 2, 3})
    sources.push_back(ex::iterate(std::vector{n, n}));

  return sources;
}
struct merge_sink : sink {
  using sink::set_error;
  template <class T> void set_error(T &&) && noexcept { std::terminate(); }
};
ex::async_semaphore shared(1);
struct indexed_failure {
  using receiver_concept = ex::receiver_tag;
  int *cause;
  void set_value(ex::consumption_report) && noexcept { std::terminate(); }
  void set_stopped() && noexcept { std::terminate(); }
  template <class E> void set_error(E error) && noexcept {
    if constexpr (std::same_as<
                      E, ex::consumption_error<ex::consumption_error<int>>>) {
      if (error.index == 0 && error.cause.index == 0)
        *cause = error.cause.cause;
    }
  }
};
bool merged_failure() {
  int result{};

  auto source = ex::merge(std::vector{ex::iterate(std::vector{1})});
  auto work = ex::bounded_consume(
      std::move(source), [](int &, std::size_t) { return ex::just_error(42); },
      std::size_t{1});
  auto operation = ex::connect(std::move(work), indexed_failure{&result});
  ex::start(operation);

  return result == 42;
}
bool nested(bool alias) {
  observation result;

  auto next = [] { return inline_next<int>{{}}; };
  auto child = ex::from_next<int>(ex::admit_with(shared, next));

  auto process = [](int &, std::size_t, std::size_t) { return ex::just(); };

  if (alias) {
    auto outer = ex::from_next<decltype(child)>(ex::admit_with(
        shared, [child] { return ex::just(std::optional{child}); }));

    auto rejected = [&](auto source) {
      observation out;
      auto work = ex::bounded_merge_each(std::move(source), process,
                                         ex::merge_limits{1, 1});
      auto op = ex::connect(std::move(work), merge_sink{{&out, {}}});
      ex::start(op);

      return out.terminals == 1 && out.failure.has_value() &&
             shared.try_acquire();
    };

    return rejected(outer) && rejected(ex::take(std::move(outer), 1));
  }

  auto work =
      ex::bounded_merge(std::vector{child}, process, ex::merge_limits{1, 1});
  auto op = ex::connect(std::move(work), merge_sink{{&result, {}}});
  ex::start(op);

  return result.terminals == 1 && result.report.completed == 1;
}
struct quota_receiver {
  using receiver_concept = ex::receiver_tag;
  int *out;
  void set_value(ex::consumption_report r) && noexcept {
    *out += r.completed == 1 ? 1 : 100;
  }
  void set_stopped() && noexcept { std::terminate(); }
  template <class T> void set_error(T e) && noexcept {
    if constexpr (std::same_as<T, ex::consumption_error<ex::consumption_error<
                                      std::exception_ptr>>>) {
      if (e.index == 0 && e.cause.index == 0) {
        try {
          std::rethrow_exception(e.cause.cause);
        } catch (const std::invalid_argument &) {
          *out -= 1;
          return;
        }
      }
    }

    std::terminate();
  }
};
bool nested_merge(bool alias) {
  ex::async_semaphore permit[2]{ex::async_semaphore(1), ex::async_semaphore(1)};
  auto child = ex::from_next<int>(ex::admit_with(
      permit[alias ? 0 : 1], [] { return ex::just(std::optional<int>{}); }));
  auto outer = ex::from_next<decltype(child)>(
      ex::admit_with(permit[0], [child, once = true]() mutable {
        return ex::just(std::exchange(once, false)
                            ? std::optional{child}
                            : std::optional<decltype(child)>{});
      }));
  auto source = ex::merge(std::vector{outer});
  auto work = ex::bounded_merge_each(
      std::move(source),
      [](int &, std::size_t, std::size_t) { return ex::just(); },
      ex::merge_limits{1, 1});

  int out{};
  auto op = ex::connect(std::move(work), quota_receiver{&out});
  ex::start(op);

  const bool completed = out == (alias ? -1 : 1) && permit[0].try_acquire() &&
                         permit[1].try_acquire();
  permit[0].close();

  permit[1].close();

  return completed;
}
struct cancelled_merge {
  using receiver_concept = ex::receiver_tag;
  std::stop_token token;
  int *result;
  auto get_env() const noexcept { return ex::prop{ex::get_stop_token, token}; }
  void set_value(ex::consumption_report) && noexcept { std::terminate(); }
  void set_stopped() && noexcept {
    if (*result)
      std::terminate();

    *result = 1;
  }
  template <class E> void set_error(E error) && noexcept {
    if constexpr (std::same_as<E, ex::consumption_error<ex::consumption_error<
                                      std::exception_ptr>>>) {
      if (error.index == 1 && error.cause.index == 0) {
        if (*result)
          std::terminate();

        *result = 2;

        return;
      }
    }

    std::terminate();
  }
};

bool cancel_waiters(bool error) {
  completion_gate gates[3];

  std::stop_source stop;

  std::atomic<int> retired{};

  int calls{};

  int result{};

  auto sender = ex::bounded_merge(
      children(),
      [&](int &, std::size_t outer, std::size_t) {
        ++calls;
        return gated_process{&gates[outer], &retired, true};
      },
      ex::merge_limits{3, 2});
  auto op = ex::connect(std::move(sender),
                        cancelled_merge{stop.get_token(), &result});
  ex::start(op);

  if (calls != 2 || result)
    return false;

  if (!error)
    stop.request_stop();
  if (!gates[1].complete_one(error) || calls != 2 || result || retired != 1 ||
      gates[2].pending())
    return false;

  return gates[0].complete_one() && calls == 2 && retired == 2 &&
         result == (error ? 2 : 1);
}

bool window(bool bytes) {
  completion_gate gate;

  observation result;

  int calls{};
  auto process = [&](int &value, std::size_t outer, std::size_t inner) {
    if (std::size_t(value) != outer + 1 || inner > 1)
      std::terminate();

    ++calls;

    return gated_process{&gate, nullptr, true};
  };
  auto sender =
      bytes ? ex::bounded_merge_each(ex::iterate(children()), process,
                                     ex::merge_limits{3, 3, 7, 3})
            : ex::bounded_merge(children(), process, ex::merge_limits{3, 2});
  auto op = ex::connect(std::move(sender), merge_sink{{&result, {}}});
  ex::start(op);

  if (gate.pending() != 2 || calls != 2)
    return false;
  while (gate.complete_one())
    if (gate.pending() > 2)
      return false;

  return result.terminals == 1 && calls == 6 && result.report.completed == 3;
}
} // namespace
int main(int argc, char **argv) {
  if (argc != 2)
    return 2;

  const std::string_view id(argv[1]);
  if (id == "P1-11") {
    int sum{};

    auto seq = ex::merge(children(), 2) |
               ex::transform_each([](int v) { return v * 2; });

    auto op = ex::subscribe(std::move(seq), accept{&sum});
    if (sum)
      return 1;

    ex::start(op);

    return sum != 25 || !merged_failure();
  }
  if (id == "P2-03")
    return !(nested(false) && window(false) && cancel_waiters(true) &&
             cancel_waiters(false));
  if (id == "P2-04")
    return !(nested(true) && nested_merge(false) && nested_merge(true) &&
             window(true));

  return 2;
}
