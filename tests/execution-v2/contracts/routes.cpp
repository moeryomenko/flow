#include "target.hpp"
#include <boost/ut.hpp>
#include <flow/execution/extensions.hpp>

#include <concepts>
#include <exception>
#include <functional>
#include <stop_token>
#include <thread>
#include <tuple>
#include <type_traits>
#include <utility>

namespace {
namespace ex = flow::execution;
using namespace contract_test;
using namespace boost::ut;

using value = ex::set_value_t;
using error = ex::set_error_t;
using stopped = ex::set_stopped_t;
template <class... S> using signatures = ex::completion_signatures<S...>;

struct malformed {
  using sender_concept = ex::sender_tag;
  template <class Self, class... E>
  static consteval int get_completion_signatures() {
    return 1;
  }
};
struct empty {
  using sender_concept = ex::sender_tag;
  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    return signatures<>{};
  }
};
template <class S>
concept discoverable =
    requires { typename ex::completion_signatures_of_t<S, ex::env<>>; };
static_assert(ex::sender_in<empty, ex::env<>>);
static_assert(!ex::sender_in<malformed, ex::env<>> && !discoverable<malformed>);
static_assert(!discoverable<decltype(ex::then(ex::just(1), [] {}))>);
static_assert(
    !discoverable<decltype(ex::let_value(ex::just(), [] { return 1; }))>);
static_assert(std::same_as<ex::completion_signatures_of_t<
                               decltype(ex::then(empty{}, [] {})), ex::env<>>,
                           signatures<>>);
static_assert(
    std::same_as<ex::completion_signatures_of_t<decltype(ex::just(1))>,
                 signatures<value(int)>>);
static_assert(std::same_as<ex::completion_signatures_of_t<decltype(ex::then(
                               ex::just(), []() noexcept {}))>,
                           signatures<value()>>);
static_assert(
    std::same_as<ex::completion_signatures_of_t<decltype(ex::upon_error(
                     ex::just_error(1), [](int) noexcept { return 42; }))>,
                 signatures<value(int)>>);
static_assert(
    std::same_as<ex::completion_signatures_of_t<decltype(ex::upon_stopped(
                     ex::just_stopped(), [] { return 42; }))>,
                 signatures<value(int), error(std::exception_ptr)>>);
using dependent =
    decltype(ex::then(ex::read_env(ex::get_stop_token), [](auto) noexcept {}));
static_assert(ex::dependent_sender<dependent> && !ex::sender_in<dependent> &&
              discoverable<dependent>);

template <class Channel, class S>
concept placed = requires(const S &s) {
  ex::get_completion_scheduler<Channel>(ex::get_env(s), ex::env<>{});
};
using leaf = ex::schedule_result_t<ex::inline_scheduler>;
static_assert(
    std::same_as<ex::completion_signatures_of_t<leaf>, signatures<value()>>);
static_assert(!placed<error, leaf> && !placed<stopped, leaf>);
using transferred = decltype(ex::continues_on(
    ex::just_stopped(), std::declval<target_scheduler>()));
static_assert(!placed<stopped, transferred> && !placed<error, transferred>);
static_assert(
    !placed<error, decltype(ex::when_all(ex::just_error(1), ex::just(2)))>);

struct throwing_copy {
  throwing_copy() = default;
  throwing_copy(const throwing_copy &) { throw 17; }
  throwing_copy(throwing_copy &&) noexcept = default;
};

struct log_entry {
  std::thread::id agent;
  int calls = 0;
  int code = 0;
  bool token_seen = false;
};
template <class Token> struct observer {
  using receiver_concept = ex::receiver_tag;
  Token token;
  log_entry *out;
  auto get_env() const noexcept {
    return ex::env{ex::prop{ex::get_stop_token, token}};
  }
  void finish(int code) noexcept {
    ++out->calls;
    out->code = code;
    out->agent = std::this_thread::get_id();
  }
  void set_value(throwing_copy) && noexcept { finish(99); }
  void set_value(int n) && noexcept { finish(n); }
  void set_value() && noexcept { finish(1); }
  void set_error(int n) && noexcept { finish(-n); }
  void set_error(failure &&) && noexcept { finish(-2); }
  void set_error(std::exception_ptr) && noexcept { finish(-3); }
  void set_stopped() && noexcept { finish(-4); }
};

template <class Token> struct predecessor {
  using sender_concept = ex::sender_tag;
  Token expected;
  log_entry *out;
  delivery channel;
  template <class Self, class E>
  static consteval auto get_completion_signatures() {
    return signatures<value(int), error(int), stopped()>{};
  }
  template <class R> struct operation {
    using operation_state_concept = ex::operation_state_tag;
    predecessor source;
    R receiver;
    void start() & noexcept {
      source.out->token_seen =
          ex::get_stop_token(ex::get_env(receiver)) == source.expected;
      switch (source.channel) {
      case delivery::value:
        ex::set_value(std::move(receiver), 42);
        return;
      case delivery::error:
        ex::set_error(std::move(receiver), 42);
        return;
      case delivery::stopped:
        ex::set_stopped(std::move(receiver));
        return;
      }
    }
  };
  template <class R> auto connect(R r) const {
    return operation<R>{*this, std::move(r)};
  }
};

enum class route { direct, queued, rejected, cancelled };

template <delivery Selected, bool Throws, class Token>
void exercise(Token token) {
  for (auto channel : {delivery::value, delivery::error, delivery::stopped}) {
    for (auto path :
         {route::direct, route::queued, route::rejected, route::cancelled}) {
      log_entry log;
      int calls = 0;
      auto mapped = [&] {
        predecessor<Token> source{token, &log, channel};
        auto recover = [&](int n = 0) noexcept(!Throws) -> int {
          ++calls;
          if constexpr (Throws)
            throw 17;
          return n + 1;
        };
        if constexpr (Selected == delivery::value)
          return ex::then(source, recover);
        else if constexpr (Selected == delivery::error)
          return ex::upon_error(source, recover);
        else
          return ex::upon_stopped(source, recover);
      }();
      using E = ex::env_of_t<observer<Token>>;
      // The selected channel becomes value(int). Recovery merges that
      // value with the one already supplied by the predecessor.
      using expected = std::conditional_t<
          Selected == delivery::value,
          std::conditional_t<Throws,
                             signatures<value(int), error(std::exception_ptr),
                                        error(int), stopped()>,
                             signatures<value(int), error(int), stopped()>>,
          std::conditional_t<
              Selected == delivery::error,
              std::conditional_t<
                  Throws,
                  signatures<value(int), error(std::exception_ptr), stopped()>,
                  signatures<value(int), stopped()>>,
              std::conditional_t<
                  Throws,
                  signatures<value(int), error(int), error(std::exception_ptr)>,
                  signatures<value(int), error(int)>>>>;
      static_assert(
          std::same_as<ex::completion_signatures_of_t<decltype(mapped), E>,
                       expected>);
      int code = channel == delivery::value   ? 42
                 : channel == delivery::error ? -42
                                              : -4;
      if (channel == Selected)
        code = Throws ? -3 : channel == delivery::stopped ? 1 : 43;
      auto agent = std::this_thread::get_id();
      if (path == route::direct) {
        auto op = ex::connect(std::move(mapped), observer<Token>{token, &log});
        ex::start(op);
      } else {
        std::function<void()> resume;
        bool started = false, masked = false;
        auto target = path == route::queued
                          ? delivery::value
                          : (path == route::rejected ? delivery::error
                                                     : delivery::stopped);
        auto sender = ex::continues_on(
            std::move(mapped),
            target_scheduler{target, &started, false,
                             path == route::queued ? &resume : nullptr, false,
                             &masked});
        using transferred_signatures =
            decltype([]<class... S>(signatures<S...>) {
              if constexpr (Selected == delivery::stopped)
                return signatures<S..., error(failure), stopped()>{};
              else
                return signatures<S..., error(failure)>{};
            }(expected{}));
        static_assert(
            std::same_as<ex::completion_signatures_of_t<decltype(sender), E>,
                         transferred_signatures>);
        auto op = ex::connect(std::move(sender), observer<Token>{token, &log});
        ex::start(op);
        expect(started && masked == !token.stop_possible());
        if (path == route::queued) {
          expect(log.calls == 0_i);
          std::jthread worker(std::move(resume));
          agent = worker.get_id();
        } else
          code = path == route::rejected ? -2 : -4;
      }
      expect(calls == int(channel == Selected));
      expect(log.token_seen && log.calls == 1_i && log.agent == agent &&
             log.code == code);
    }
  }
}

template <class Token> void routes(Token token) {
  exercise<delivery::value, false>(token);
  exercise<delivery::value, true>(token);
  exercise<delivery::error, false>(token);
  exercise<delivery::error, true>(token);
  exercise<delivery::stopped, false>(token);
  exercise<delivery::stopped, true>(token);
}

} // namespace

int main() {
  using namespace boost::ut;
  "each channel follows its own terminal route"_test = [] {
    ex::inplace_stop_source local;
    std::stop_source standard;
    routes(ex::never_stop_token{});
    routes(local.get_token());
    routes(standard.get_token());
  };
  "immediate, recovery and throwing callbacks complete once"_test = [] {
    auto check = [](auto sender, int expected) {
      log_entry log;
      auto op = ex::connect(std::move(sender),
                            observer<ex::never_stop_token>{{}, &log});
      ex::start(op);
      expect(log.calls == 1_i && log.code == expected &&
             log.agent == std::this_thread::get_id());
    };
    check(ex::just(42), 42);
    check(ex::then(ex::just(), []() noexcept {}), 1);
    check(ex::upon_error(ex::just_error(2),
                         [](int x) noexcept { return x + 40; }),
          42);
    check(ex::upon_error(ex::just_error(2), [](int) { throw 1; }), -3);
    check(ex::upon_stopped(ex::just_stopped(), []() noexcept { return 42; }),
          42);
    check(ex::upon_stopped(ex::just_stopped(), [] { throw 1; }), -3);
    int n = 42;
    auto reference =
        ex::then(ex::just(), [&]() noexcept -> int & { return n; });
    static_assert(
        std::same_as<ex::completion_signatures_of_t<decltype(reference)>,
                     signatures<value(int &)>>);
    check(std::move(reference), 42);
  };
  "a const prvalue can require a throwing copy"_test = [] {
    auto source = ex::then(ex::just(),
                           []() noexcept -> const throwing_copy { return {}; });
    static_assert(std::same_as<ex::completion_signatures_of_t<decltype(source)>,
                               signatures<value(const throwing_copy &&)>>);
    auto sender = ex::continues_on(std::move(source), ex::inline_scheduler{});
    static_assert(std::same_as<
                  ex::completion_signatures_of_t<decltype(sender), ex::env<>>,
                  signatures<value(throwing_copy), error(std::exception_ptr)>>);
    log_entry log;
    auto op = ex::connect(std::move(sender),
                          observer<ex::never_stop_token>{{}, &log});
    ex::start(op);
    expect(log.calls == 1_i && log.code == -3);
  };

  "a failed capture is delivered on the target"_test = [] {
    throwing_copy data;
    auto source = ex::then(ex::just(),
                           [&]() noexcept -> throwing_copy & { return data; });
    std::function<void()> resume;
    bool started = false;
    auto sender = ex::continues_on(
        std::move(source),
        target_scheduler{delivery::value, &started, false, &resume});
    log_entry log;
    auto op = ex::connect(std::move(sender),
                          observer<ex::never_stop_token>{{}, &log});
    ex::start(op);
    expect(started && log.calls == 0_i);
    std::jthread worker(std::move(resume));
    auto agent = worker.get_id();
    worker.join();
    expect(log.calls == 1_i && log.code == -3 && log.agent == agent);
  };

  "the last child delivers the other child's error"_test = [] {
    bool started = false;
    std::function<void()> resume;
    auto late =
        ex::continues_on(ex::just(), target_scheduler{delivery::value, &started,
                                                      false, &resume});
    auto sender = ex::when_all(ex::just_error(42), std::move(late));
    log_entry log;
    auto op = ex::connect(std::move(sender),
                          observer<ex::never_stop_token>{{}, &log});
    ex::start(op);
    expect(started && log.calls == 0_i);
    std::jthread worker(std::move(resume));
    auto agent = worker.get_id();
    worker.join();
    expect(log.calls == 1_i && log.code == -42 && log.agent == agent);
  };

  "start two children and transfer the joined value"_test = [] {
    auto scheduler = ex::inline_scheduler{};
    auto joined = ex::when_all(ex::starts_on(scheduler, ex::just(20)),
                               ex::starts_on(scheduler, ex::just(22)));
    auto sum = ex::then(std::move(joined),
                        [](int a, int b) noexcept { return a + b; });
    auto result = ex::sync_wait(ex::continues_on(std::move(sum), scheduler));
    expect(result.has_value() && std::get<0>(*result) == 42_i);
  };
}
