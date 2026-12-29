#include "../consumer/signature-fixtures.hpp"
#include <array>
#include <concepts>
#include <execution>
#include <memory>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace {
namespace ex = flow::execution;
namespace sig = signature_test;
struct result {
  using receiver_concept = ex::receiver_tag;
  int *value;
  void set_value(int n) && noexcept { *value = n; }
  void set_stopped() && noexcept { std::terminate(); }
  void set_error(auto &&) && noexcept { std::terminate(); }
};
struct event {
  using receiver_concept = ex::receiver_tag;
  int &state;
  int number;
  void set_value() && noexcept { state = 10 * state + number; }
  void set_stopped() && noexcept { std::terminate(); }
  void set_error(auto &&) && noexcept { std::terminate(); }
};
bool fifo() {
  ex::run_loop loop;

  int value{};
  auto a = ex::connect(ex::schedule(loop.get_scheduler()), event{value, 1});
  auto b = ex::connect(ex::schedule(loop.get_scheduler()), event{value, 2});

  ex::start(a);
  ex::start(b);

  loop.finish();
  loop.run();

  return value == 12;
}
bool bulk() {
  int count{}, calls{};
  auto work =
      ex::bulk(ex::just(), std::execution::seq, 4, [&](int &&index) noexcept {
        ++calls;
        count = count * 10 + index;
        index = 10;
      });

  using invalid =
      decltype(ex::bulk(ex::just(), std::execution::seq, 1, [](int &) {}));

  using E = ex::env_of_t<event>;

  using S = decltype(work);

  static_assert(std::same_as<E, sig::E>);

  static_assert(ex::sender_in<S, E>);

  static_assert(
      ex::detail::receiver_of<event, ex::completion_signatures_of_t<S, E>>);

  static_assert(ex::detail::sender_to<S, event> &&
                std::invocable<ex::connect_t, S, event>);

  static_assert(!ex::detail::sender_to<invalid, event> &&
                !std::invocable<ex::connect_t, invalid, event>);

  return !ex::sender_in<invalid, sig::E> && ex::sync_wait(std::move(work)) &&
         count == 123 && calls == 4;
}
template <bool Safe> struct environment {
  static constexpr bool safe = Safe;
};

template <class Base, bool Safe> struct contextual : Base {
  environment<Safe> get_env() const noexcept { return {}; }
};

struct dependent {
  using sender_concept = ex::sender_tag;
  bool fail{};

  template <class Self, class E>
    requires requires { E::safe; }
  static consteval auto get_completion_signatures() {
    return sig::V{};
  }

  template <class R>
    requires requires { ex::env_of_t<R>::safe; }
  auto connect(R r) && noexcept(ex::env_of_t<R>::safe) {
    if constexpr (!ex::env_of_t<R>::safe)
      if (fail)
        throw std::runtime_error("connect");

    return ex::connect(ex::just(7), std::move(r));
  }
};

template <bool Safe> bool check_context() {
  using R = contextual<result, Safe>;

  using Wrong = contextual<event, Safe>;

  using E = ex::env_of_t<R>;

  static_assert(std::same_as<E, ex::env_of_t<Wrong>>);

  static_assert(ex::dependent_sender<dependent> && !ex::sender_in<dependent>);

  static_assert(!ex::sender_in<dependent, ex::env_of_t<result>> &&
                !ex::detail::sender_to<dependent, result> &&
                !std::invocable<ex::connect_t, dependent, result>);

  static_assert(ex::sender_in<dependent, E>);

  using Sigs = ex::completion_signatures_of_t<dependent, E>;

  static_assert(std::same_as<Sigs, sig::V>);

  static_assert(ex::detail::receiver_of<R, Sigs> &&
                ex::detail::sender_to<dependent, R> &&
                std::invocable<ex::connect_t, dependent, R>);

  static_assert(!ex::detail::receiver_of<Wrong, Sigs> &&
                !ex::detail::sender_to<dependent, Wrong> &&
                !std::invocable<ex::connect_t, dependent, Wrong>);

  // An empty signature set is valid and does not imply a connect operation.
  using Empty = sig::leaf<>;

  static_assert(ex::sender_in<Empty, E>);

  static_assert(
      std::same_as<ex::completion_signatures_of_t<Empty, E>, sig::Empty>);

  static_assert(ex::detail::receiver_of<R, sig::Empty> &&
                !ex::detail::sender_to<Empty, R> &&
                !std::invocable<ex::connect_t, Empty, R>);

  int value{};

  static_assert(noexcept(ex::connect(dependent{}, R{{&value}})) == Safe);

  auto op = ex::connect(dependent{}, R{{&value}});
  if (value)
    return false;

  ex::start(op);
  if (value != 7)
    return false;

  if constexpr (!Safe) {
    try {
      (void)ex::connect(dependent{true}, R{{&value}});
      return false;
    } catch (const std::runtime_error &error) {
      return std::string_view(error.what()) == "connect" && value == 7;
    }
  }

  return true;
}

bool connect() {
  auto s = ex::just(42);

  using S = decltype(s);

  using E = ex::env_of_t<result>;

  static_assert(
      ex::sender_in<S, E> &&
      ex::detail::receiver_of<result, ex::completion_signatures_of_t<S, E>>);

  static_assert(ex::detail::sender_to<S, result> &&
                !ex::detail::sender_to<S, event>);

  int n{};

  static_assert(noexcept(ex::connect(std::move(s), result{&n})));

  auto op = ex::connect(std::move(s), result{&n});
  if (n)
    return false;

  ex::start(op);

  return n == 42;
}
struct stoppable {
  using sender_concept = ex::sender_tag;
  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    return ex::completion_signatures<ex::set_value_t(int),
                                     ex::set_stopped_t()>{};
  }
  template <class R> auto connect(R r) const {
    return ex::connect(ex::just_stopped(), std::move(r));
  }
};
bool waits() {
  auto value = ex::sync_wait(ex::just(5));
  auto stopped = ex::sync_wait(stoppable{});
  try {
    (void)ex::sync_wait(ex::then(ex::just(), []() -> int { throw 9; }));
  } catch (int n) {
    return n == 9 && value && std::get<0>(*value) == 5 && !stopped;
  }

  return false;
}
template <class S> bool returns(S s, int expected) {
  auto r = ex::sync_wait(std::move(s));
  return r && std::get<0>(*r) == expected;
}
struct alternative {
  using sender_concept = ex::sender_tag;
  bool second;
  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    return ex::completion_signatures<ex::set_value_t(int),
                                     ex::set_value_t(double)>{};
  }
  template <class R> struct operation {
    using operation_state_concept = ex::operation_state_tag;
    bool second;
    R r;
    void start() & noexcept {
      if (second)
        ex::set_value(std::move(r), 2.5);
      else
        ex::set_value(std::move(r), 1);
    }
  };
  template <class R> auto connect(R r) const {
    return operation<R>{second, std::move(r)};
  }
};
bool wait_variant() {
  auto first = ex::sync_wait_with_variant(alternative{false});
  auto second = ex::sync_wait_with_variant(alternative{true});

  return first && second &&
         std::get<0>(std::get<std::tuple<int>>(*first)) == 1 &&
         std::get<0>(std::get<std::tuple<double>>(*second)) == 2.5;
}
bool future() {
  ex::simple_counting_scope scope;

  int calls{};
  {
    auto dropped = ex::spawn_future(ex::then(ex::just(), [&] { ++calls; }),
                                    scope.get_token());
    (void)dropped;
  }

  auto kept = ex::spawn_future(ex::just(45), scope.get_token());

  return returns(std::move(kept), 45) && ex::sync_wait(scope.join()) &&
         calls == 1;
}
} // namespace
int main(int argc, char **argv) {
  if (argc != 2)
    return 2;

  const std::string_view id(argv[1]);
  if (id == "P0-07")
    return !(bulk() && connect() && check_context<true>() &&
             check_context<false>());
  if (id == "EX-036") {
    ex::run_loop loop;
    auto scheduler = loop.get_scheduler();
    auto s = ex::schedule(scheduler);
    bool same = ex::get_completion_scheduler<ex::set_value_t>(
                    ex::get_env(s), sig::E{}) == scheduler;

    loop.finish();
    loop.run();

    return !same;
  }
  if (id == "EX-037") {
    auto s = ex::schedule(ex::inline_scheduler{});

    using domain = decltype(ex::get_completion_domain<ex::set_value_t>(
        ex::get_env(s), sig::E{}));

    return !(std::same_as<domain, ex::default_domain> && ex::sync_wait(s));
  }
  if (id == "EX-039") {
    using domain = ex::indeterminate_domain<ex::default_domain>;

    auto s = domain::transform_sender(ex::start_t{}, ex::just(4), sig::E{});

    return !returns(std::move(s), 4);
  }
  if (id == "EX-047")
    return !(ex::sender<sig::good> && ex::sender_in<sig::dep, sig::E> &&
             !ex::sender_in<sig::bad, sig::E> &&
             ex::sender_in<sig::leaf<>, sig::E>);
  if (id == "EX-048") {
    using mixed = sig::leaf<ex::set_value_t(), ex::set_error_t(long),
                            ex::set_stopped_t()>;

    return !(
        std::same_as<ex::value_types_of_t<mixed>, std::variant<std::tuple<>>> &&
        std::same_as<ex::error_types_of_t<mixed>, std::variant<long>> &&
        ex::sends_stopped<mixed> &&
        !std::same_as<ex::value_types_of_t<mixed>,
                      ex::value_types_of_t<sig::leaf<>>>);
  }
  if (id == "EX-052")
    return !(sig::exact_int<sig::dep, sig::E> &&
             sig::unusable<sig::bad, sig::E> &&
             std::same_as<ex::completion_signatures_of_t<sig::dep &, sig::E>,
                          ex::completion_signatures<ex::set_value_t(int &)>>);
  if (id == "EX-053")
    return !connect();
  if (id == "EX-069")
    return !returns(ex::let_value(ex::just(std::make_unique<int>(17)),
                                  [](auto &v) { return ex::just(*v + 1); }),
                    18);
  if (id == "EX-070")
    return !returns(ex::let_error(ex::just_error(23),
                                  [](int &e) { return ex::just(e + 1); }),
                    24);
  if (id == "EX-071")
    return !returns(
        ex::let_stopped(ex::just_stopped(), [] { return ex::just(19); }), 19);
  if (id == "EX-075") {
    auto r = ex::sync_wait(ex::when_all(ex::just(2), ex::just(3)));

    return !(r && *r == std::tuple{2, 3} && !std::invocable<ex::when_all_t> &&
             !ex::sender_in<decltype(ex::when_all(alternative{})), sig::E>);
  }
  if (id == "EX-076") {
    auto r = ex::sync_wait(
        ex::when_all_with_variant(alternative{true}, alternative{false}));

    return !(r && std::get<0>(*r).index() == 1 && std::get<1>(*r).index() == 0);
  }
  if (id == "EX-081")
    return !future();
  if (id == "EX-082")
    return !waits();
  if (id == "EX-083")
    return !wait_variant();
  if (id == "EX-085")
    return !(sig::unusable<sig::bad, sig::E> &&
             sig::constant_query<sig::leaf<>, sig::E> &&
             std::same_as<ex::completion_signatures_of_t<sig::leaf<>, sig::E>,
                          sig::Empty> &&
             sig::exact_int<sig::relay<sig::good>, sig::E>);
  if (id == "EX-088")
    return !fifo();

  return 2;
}
