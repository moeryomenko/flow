#include "bounded-support.hpp"
#include "target.hpp"
#include <boost/ut.hpp>
#include <flow/io.hpp>
#include <functional>
#include <tuple>
#include <variant>

using namespace boost::ut;
using namespace test_support;
namespace {
template <class F> struct error_sink {
  using receiver_concept = ex::receiver_tag;
  F record;
  void set_error(auto error) && noexcept { record(std::move(error)); }
  void set_value(ex::consumption_report) && noexcept { std::terminate(); }
  void set_stopped() && noexcept { std::terminate(); }
};

struct explicit_error {
  explicit_error() = default;
  explicit explicit_error(explicit_error &&) noexcept = default;
};

template <class Error> struct failing_source {
  using sender_concept = ex::sender_tag;
  template <class Self, class E>
  static consteval auto get_completion_signatures() {
    return ex::completion_signatures<ex::set_value_t(std::optional<int>),
                                     ex::set_error_t(Error)>{};
  }
  template <class R> struct operation {
    using operation_state_concept = ex::operation_state_tag;
    R receiver;
    void start() & noexcept {
      if constexpr (std::same_as<Error, explicit_error>)
        ex::set_error(std::move(receiver), explicit_error{});
      else
        ex::set_error(std::move(receiver),
                      flow::io::io_error{
                          .operation = flow::io::operation_kind::write,
                          .confirmed_bytes = 42,
                          .effects = flow::io::effect_state::confirmed_prefix});
    }
  };
  auto connect(auto receiver) && { return operation{std::move(receiver)}; }
};

struct join_sink {
  using receiver_concept = ex::receiver_tag;
  bool *joined;
  auto get_env() const noexcept {
    return ex::prop{ex::get_start_scheduler, ex::inline_scheduler{}};
  }
  void set_value() && noexcept { *joined = true; }
  void set_stopped() && noexcept { std::terminate(); }
};

auto source(std::shared_ptr<std::atomic<int>> live, int &pulls, int count = 1) {
  return [live, &pulls, count] {
    std::optional<tracked_item> value;
    if (pulls < count)
      value.emplace(live, pulls);
    ++pulls;
    return inline_next<tracked_item>{std::move(value)};
  };
}
} // namespace

int main() {
  "error capture accepts an explicit nonthrowing move"_test = [] {
    int calls = 0;
    auto op = ex::connect(
        ex::bounded_consume<int>(
            [] { return failing_source<explicit_error>{}; },
            [](int &, std::size_t) { return ex::just(); }, 1),
        error_sink{[&](auto error) noexcept {
          if constexpr (std::same_as<decltype(error.cause), explicit_error>)
            ++calls;
        }});
    ex::start(op);
    expect(calls == 1);
  };

  "source preserves typed partial I/O effects"_test = [] {
    int calls = 0;
    auto op = ex::connect(
        ex::bounded_consume<int>(
            [] { return failing_source<flow::io::io_error>{}; },
            [](int &, std::size_t) { return ex::just(); }, 1),
        error_sink{[&](auto error) noexcept {
          if constexpr (std::same_as<decltype(error.cause), flow::io::io_error>)
            if (!error.index && error.phase == ex::consumption_phase::next &&
                error.cause.confirmed_bytes == 42 &&
                error.cause.effects == flow::io::effect_state::confirmed_prefix)
              ++calls;
        }});
    ex::start(op);
    expect(calls == 1);
  };

  "first published error wins and discarded owners retire before delivery"_test =
      [] {
        auto live = std::make_shared<std::atomic<int>>();
        int pulls = 0, calls = 0;
        completion_gate first, second;
        std::weak_ptr<int> discarded;
        auto process = [&](tracked_item &, std::size_t i) {
          return ex::let_error(
              gated_process{i ? &second : &first, nullptr},
              [&, i](std::exception_ptr) {
                auto charge = std::make_shared<int>(int(i));
                if (!i)
                  discarded = charge;
                return ex::just_error(
                    std::make_unique<std::shared_ptr<int>>(std::move(charge)));
              });
        };
        auto op =
            ex::connect(ex::bounded_consume<tracked_item>(
                            source(live, pulls, 4), process, 2),
                        error_sink{[&](auto error) noexcept {
                          if constexpr (!std::same_as<decltype(error.cause),
                                                      std::exception_ptr>)
                            if (discarded.expired() && *live == 0 &&
                                **error.cause == 1 && error.index == 1)
                              ++calls;
                        }});
        ex::start(op);
        expect(second.complete_one(true) && calls == 0 && pulls == 2);
        expect(first.complete_one(true) && calls == 1 && pulls == 2);
      };

  "a scope cannot join or refill while a retained child borrows the item"_test =
      [] {
        auto live = std::make_shared<std::atomic<int>>();
        int pulls = 0;
        bool joined = false, finished = false;
        ex::simple_counting_scope scope;
        flow::native_detail::detail::child_retirement *hold{};
        auto process = [&](tracked_item &, std::size_t) {
          return ex::then(ex::read_env([&](const auto &env) noexcept {
                            hold = &env.query(ex::detail::retirement_query{});
                            hold->retain();
                            return 0;
                          }),
                          [](int) noexcept {});
        };
        auto sender =
            ex::bounded_consume<tracked_item>(source(live, pulls, 2), process,
                                              1) |
            ex::then([&](ex::consumption_report report) noexcept {
              finished = report.completed == 2;
            }) |
            ex::upon_error([](auto &&) noexcept { std::terminate(); });
        ex::spawn(std::move(sender), scope.get_token());
        scope.close();
        auto join = ex::connect(scope.join(), join_sink{&joined});
        ex::start(join);
        expect(!joined && !finished && pulls == 1 && *live == 1);
        hold->release();
        expect(!joined && !finished && pulls == 2 && *live == 1);
        hold->release();
        expect(joined && finished && pulls == 3 && *live == 0);
      };

  "when_any drains the losing child before slot reuse"_test = [] {
    auto live = std::make_shared<std::atomic<int>>();
    int pulls = 0;
    completion_gate gate;
    std::atomic<int> retired{};
    auto process = [&](tracked_item &, std::size_t) {
      return ex::then(ex::when_any(ex::just(), gated_process{&gate, &retired}),
                      [](auto &&) noexcept {});
    };
    int done = 0;
    auto sender =
        ex::bounded_consume<tracked_item>(source(live, pulls, 2), process, 1) |
        ex::then([&](auto) noexcept { done = retired; }) |
        ex::upon_error([](auto &&) noexcept { std::terminate(); });
    ex::simple_counting_scope scope;
    ex::spawn(std::move(sender), scope.get_token());
    expect(gate.pending() == 1u && *live == 1 && pulls == 1);
    expect(gate.complete_one() && retired == 1 && pulls == 2 && *live == 1);
    expect(gate.complete_one() && done == 2 && *live == 0);
    scope.close();
    expect(ex::sync_wait(scope.join()).has_value());
  };

  "handoff rejection keeps the packet but releases use before the item"_test =
      [] {
        using namespace contract_test;
        auto live = std::make_shared<std::atomic<int>>();
        int pulls = 0, calls = 0;
        bool started = false, released = false;
        std::weak_ptr<int> borrow, charge;
        std::shared_ptr<void> saved;
        std::function<void()> resume;
        auto process = [&](tracked_item &item, std::size_t) {
          return ex::with_resource(
              ex::just(7),
              [&](int &) {
                auto pin = std::make_shared<int>(item.value);
                auto lease = std::make_shared<int>(42);
                borrow = pin;
                charge = lease;
                auto work = ex::then(
                    ex::just(), [pin = std::move(pin),
                                 lease = std::move(lease)]() mutable noexcept {
                      (void)pin;
                      return std::move(lease);
                    });
                auto delivery = ex::deliver_on_preserving(
                    std::move(work), target_scheduler{delivery::error, &started,
                                                      false, &resume});
                return ex::then(std::move(delivery), [](auto) noexcept {});
              },
              [&](int &) noexcept {
                return ex::then(ex::just(), [&]() noexcept {
                  released = borrow.expired() && *live == 1 && item.value == 0;
                });
              });
        };
        {
          auto op = ex::connect(
              ex::bounded_consume<tracked_item>(source(live, pulls), process,
                                                1),
              error_sink{[&](auto error) noexcept {
                if constexpr (requires { error.cause.source_outcome(); }) {
                  static_assert(
                      !std::copy_constructible<decltype(error.cause)>);
                  if (released && *live == 0 && error.index == 0)
                    ++calls;
                  saved = std::make_shared<decltype(error.cause)>(
                      std::move(error.cause));
                }
              }});
          ex::start(op);
          expect(started && !released && *live == 1 && !borrow.expired());
          resume();
          expect(released && calls == 1 && pulls == 1);
        }
        expect(saved && !charge.expired() && borrow.expired());
        saved.reset();
        expect(charge.expired());
      };
}
