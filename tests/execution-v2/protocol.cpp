#include "consumer/signature-fixtures.hpp"
#include <flow/execution.hpp>

#include <boost/ut.hpp>

#include <concepts>
#include <exception>
#include <functional>
#include <memory>
#include <stop_token>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>

namespace {

namespace ex = flow::execution;

struct priority_t : ex::forwarding_query_t {};
struct private_query_t {};
struct missing_query_t {};

struct category_tag {};

struct first_category {
  constexpr int query(category_tag &) const noexcept { return 1; }
  constexpr int query(category_tag &&) const noexcept { return 1; }
};

struct second_category {
  constexpr int query(category_tag) const noexcept { return 2; }
};

struct borrowed_environment {
  constexpr borrowed_environment() noexcept = default;
  borrowed_environment(borrowed_environment &&) = delete;
  constexpr int query(priority_t) const noexcept { return 11; }
  constexpr int query(private_query_t) const noexcept { return 13; }
};

struct borrowed_attributes {
  const borrowed_environment &environment;
  constexpr const borrowed_environment &get_env() const noexcept {
    return environment;
  }
};

template <class E, class Q>
concept has_property =
    requires(const E &environment, Q query) { environment.query(query); };

constexpr bool environment_lookup() {
  const borrowed_environment source;
  const borrowed_attributes attributes{source};
  const auto properties =
      ex::env{ex::prop{priority_t{}, 7}, std::cref(ex::get_env(attributes))};

  using Forwarding = ex::detail::forwarding_env<const borrowed_environment &>;

  static_assert(has_property<Forwarding, priority_t>);

  static_assert(!has_property<Forwarding, private_query_t>);

  static_assert(!has_property<decltype(properties), missing_query_t>);

  static_assert(!std::is_copy_assignable_v<decltype(properties)>);

  static_assert(std::same_as<ex::env_of_t<borrowed_attributes>,
                             const borrowed_environment &>);

  return &ex::get_env(attributes) == &source &&
         properties.query(priority_t{}) == 7 &&
         properties.query(private_query_t{}) == 13;
}

static_assert(environment_lookup());
static_assert(
    ex::env{first_category{}, second_category{}}.query(category_tag{}) == 1);
static_assert(ex::forwarding_query(priority_t{}));
static_assert(!ex::forwarding_query(private_query_t{}));
static_assert(std::same_as<ex::env_of_t<int>, ex::env<>>);
static_assert(ex::unstoppable_token<ex::stop_token_of_t<ex::env<>>>);
static_assert(
    std::same_as<decltype(ex::get_domain(ex::env<>{})), ex::default_domain>);

struct invalid_stop {
  constexpr int query(ex::get_stop_token_t) const noexcept { return 0; }
};

static_assert(!std::invocable<ex::get_stop_token_t, invalid_stop>);
static_assert(ex::stoppable_token<ex::inplace_stop_token>);
static_assert(ex::stoppable_token<std::stop_token>);
static_assert(!ex::unstoppable_token<std::stop_token>);
static_assert(!ex::stoppable_token<int>);
static_assert(std::same_as<ex::stop_token_of_t<decltype(ex::prop{
                               ex::get_stop_token, std::stop_token{}})>,
                           std::stop_token>);
static_assert(std::same_as<decltype(ex::get_allocator(ex::prop{
                               ex::get_allocator, std::allocator<int>{}})),
                           const std::allocator<int> &>);

struct integer_receiver {
  using receiver_concept = ex::receiver_tag;
  int *result;
  void set_value(int value) && noexcept { *result = value; }
};

struct final_receiver final : integer_receiver {};

struct throwing_copy_receiver : integer_receiver {
  explicit throwing_copy_receiver(int *result) noexcept
      : integer_receiver{result} {}
  throwing_copy_receiver(throwing_copy_receiver &&) noexcept = default;
  throwing_copy_receiver(const throwing_copy_receiver &other) noexcept(false)
      : integer_receiver{other.result} {}
};

struct throwing_move_receiver : integer_receiver {
  throwing_move_receiver(throwing_move_receiver &&) noexcept(false);
};

struct wrong_terminal {
  void set_value(int) && noexcept(false);
  int set_error(int) && noexcept;
  int set_stopped() && noexcept;
};

static_assert(ex::receiver<integer_receiver>);
static_assert(ex::receiver<final_receiver>);
static_assert(std::is_final_v<final_receiver>);
static_assert(ex::receiver<throwing_copy_receiver &>);
static_assert(!ex::receiver<throwing_move_receiver>);
static_assert(!std::invocable<ex::set_value_t, integer_receiver &, int>);
static_assert(!std::invocable<ex::set_value_t, const integer_receiver, int>);
static_assert(!std::invocable<ex::set_value_t, wrong_terminal, int>);
static_assert(!std::invocable<ex::set_error_t, wrong_terminal, int>);
static_assert(!std::invocable<ex::set_stopped_t, wrong_terminal>);
static_assert(noexcept(ex::set_value(integer_receiver{}, 1)));
static_assert(
    std::same_as<decltype(ex::set_value(integer_receiver{}, 1)), void>);

template <class R> struct leaf_state {
  using operation_state_concept = ex::operation_state_tag;

  explicit leaf_state(R target) noexcept : target(std::move(target)) {}
  leaf_state(leaf_state &&) = delete;

  void start() & noexcept { ex::set_value(std::move(target), 42); }

  R target;
};

struct malformed_state {
  using operation_state_concept = ex::operation_state_tag;
  int start() & noexcept;
};

struct leaf {
  using sender_concept = ex::sender_tag;

  template <class Self> static consteval auto get_completion_signatures() {
    return ex::completion_signatures<ex::set_value_t(int)>{};
  }

  template <class R> auto connect(R destination) const noexcept {
    return leaf_state<R>{std::move(destination)};
  }
};

struct receiver_without_channel {
  using receiver_concept = ex::receiver_tag;
};

struct dependent_leaf {
  using sender_concept = ex::sender_tag;

  template <class Self, class Env>
  static consteval auto get_completion_signatures() {
    if constexpr (std::same_as<Self, const dependent_leaf &>) {
      return ex::completion_signatures<ex::set_value_t(int &)>{};
    } else {
      return ex::completion_signatures<ex::set_value_t(int)>{};
    }
  }
};

struct malformed_leaf {
  using sender_concept = ex::sender_tag;

  template <class Self, class... Env>
  static consteval int get_completion_signatures() {
    return 0;
  }
};

struct nonconstant_leaf {
  using sender_concept = ex::sender_tag;

  template <class Self, class... Env> static auto get_completion_signatures() {
    return ex::completion_signatures<ex::set_value_t(int)>{};
  }
};

struct unrelated_discovery_error : std::exception {};

struct throw_dependent_leaf {
  using sender_concept = ex::sender_tag;
  template <class Self, class... Env>
  static consteval auto get_completion_signatures()
      -> ex::completion_signatures<ex::set_value_t(int)> {
    if constexpr (sizeof...(Env) == 0)
      throw ex::dependent_sender_error{};

    return {};
  }
};

struct throw_unrelated_leaf {
  using sender_concept = ex::sender_tag;
  template <class Self, class... Env>
  static consteval auto get_completion_signatures()
      -> ex::completion_signatures<ex::set_value_t(int)> {
    if constexpr (sizeof...(Env) == 0)
      throw unrelated_discovery_error{};

    return {};
  }
};

struct typed_leaf {
  using sender_concept = ex::sender_tag;

  template <class Self, class... Env>
  static consteval auto get_completion_signatures() {
    return ex::completion_signatures<
        ex::set_value_t(int &), ex::set_value_t(int), ex::set_value_t(),
        ex::set_error_t(int &), ex::set_error_t(int), ex::set_stopped_t()>{};
  }
};

struct no_value_leaf {
  using sender_concept = ex::sender_tag;

  template <class Self, class... Env>
  static consteval auto get_completion_signatures() {
    return ex::completion_signatures<ex::set_error_t(int)>{};
  }
};

struct empty_value_leaf {
  using sender_concept = ex::sender_tag;

  template <class Self, class... Env>
  static consteval auto get_completion_signatures() {
    return ex::completion_signatures<ex::set_value_t()>{};
  }
};

struct stoppable_leaf {
  using sender_concept = ex::sender_tag;

  template <class Self, class... Env>
  static consteval auto get_completion_signatures() {
    if constexpr (sizeof...(Env) == 0) {
      return ex::completion_signatures<ex::set_value_t(),
                                       ex::set_stopped_t()>{};
    } else {
      return ex::completion_signatures<ex::set_value_t()>{};
    }
  }
};

struct inlined_destination {
  using receiver_concept = ex::receiver_tag;
  static inlined_destination make_receiver_for(int *) noexcept { return {}; }
};

struct move_only_leaf {
  using sender_concept = ex::sender_tag;
  std::unique_ptr<int> value;

  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    return ex::completion_signatures<ex::set_value_t(std::unique_ptr<int>)>{};
  }
};

#if defined(SCHED_FLOW_EXECUTION_STRICT_CXX26)
consteval bool catches_dependency() {
  try {
    static_cast<void>(ex::get_completion_signatures<dependent_leaf>());
  } catch (const ex::dependent_sender_error &) {
    return true;
  }

  return false;
}

consteval bool catches_malformed_answer() {
  try {
    static_cast<void>(ex::get_completion_signatures<malformed_leaf>());
  } catch (const ex::dependent_sender_error &) {
    return false;
  } catch (const std::exception &) {
    return true;
  }

  return false;
}
#endif

template <class... E>
concept legal_discovery_arity =
    requires { ex::get_completion_signatures<leaf, E...>(); };

template <class Sig>
concept well_formed_signature =
    requires { typename ex::completion_signatures<Sig>; };

template <class S>
concept single_integer_value = requires {
  typename ex::value_types_of_t<S, ex::env<>, std::type_identity_t,
                                std::type_identity_t>;
};

using state = ex::connect_result_t<leaf, integer_receiver>;
static_assert(ex::enable_sender<leaf>);
static_assert(ex::sender<leaf>);
static_assert(ex::sender_in<leaf>);
static_assert(ex::sender_in<leaf, ex::env<>>);
static_assert(!ex::dependent_sender<leaf>);
static_assert(ex::operation_state<state>);
static_assert(!ex::operation_state<state &>);
static_assert(!ex::operation_state<malformed_state>);
static_assert(!std::default_initializable<state> && !std::movable<state>);
static_assert(!std::invocable<ex::start_t, state>);
static_assert(noexcept(ex::start(std::declval<state &>())));
static_assert(std::same_as<decltype(ex::start(std::declval<state &>())), void>);
static_assert(!std::invocable<ex::connect_t, leaf, receiver_without_channel>);
static_assert(ex::inlinable_receiver<inlined_destination, int>);
static_assert(!ex::inlinable_receiver<inlined_destination, long>);
static_assert(noexcept(ex::connect(leaf{}, integer_receiver{})));
static_assert(noexcept(ex::connect(leaf{}, throwing_copy_receiver{nullptr})));
static_assert(!noexcept(ex::connect(leaf{},
                                    std::declval<throwing_copy_receiver &>())));
// The CTest target always evaluates these assertions. A syntax-only tool
// can parse the test without constexpr exception support.
#if defined(SCHED_FLOW_EXECUTION_STRICT_CXX26)
static_assert(catches_dependency() && catches_malformed_answer());
static_assert(ex::dependent_sender<dependent_leaf>);
#endif
#if !defined(SCHED_FLOW_EXECUTION_STRICT_CXX26)
static_assert(
    std::same_as<decltype(ex::get_completion_signatures<malformed_leaf>()),
                 ex::detail::invalid_signature_result>);
using environment_sender = decltype(ex::read_env(ex::get_stop_token));
using nested_environment_sender =
    decltype(ex::read_env(ex::get_stop_token) | ex::then([](auto) noexcept {}));
static_assert(ex::dependent_sender<dependent_leaf>);
static_assert(ex::dependent_sender<environment_sender>);
static_assert(ex::dependent_sender<nested_environment_sender>);
static_assert(!ex::sender_in<nested_environment_sender>);
static_assert(ex::sender_in<nested_environment_sender, ex::env<>>);
#endif
static_assert(!ex::sender_in<dependent_leaf>);
static_assert(ex::sender_in<dependent_leaf, ex::env<>>);
static_assert(!ex::sender_in<malformed_leaf, ex::env<>>);
static_assert(!ex::dependent_sender<malformed_leaf>);
static_assert(!ex::sender_in<nonconstant_leaf, ex::env<>>);
static_assert(!ex::dependent_sender<nonconstant_leaf>);
#if defined(SCHED_FLOW_EXECUTION_STRICT_CXX26)
static_assert(ex::dependent_sender<throw_dependent_leaf>);
#else
static_assert(!ex::dependent_sender<throw_dependent_leaf>);
#endif
static_assert(!ex::dependent_sender<throw_unrelated_leaf>);
static_assert(!ex::sender_in<throw_dependent_leaf>);
static_assert(ex::sender_in<throw_dependent_leaf, ex::env<>>);
using malformed_composition =
    decltype(malformed_leaf{} | ex::then([](auto) noexcept {}));
static_assert(!ex::sender_in<malformed_composition, ex::env<>>);
static_assert(!ex::dependent_sender<malformed_composition>);
static_assert(!legal_discovery_arity<ex::env<>, ex::env<>>);
static_assert(!well_formed_signature<ex::set_error_t()>);
static_assert(!well_formed_signature<ex::set_stopped_t(int)>);
static_assert(!well_formed_signature<ex::set_value_t(int) noexcept>);
static_assert(single_integer_value<leaf>);
static_assert(!single_integer_value<typed_leaf>);
static_assert(!single_integer_value<empty_value_leaf>);
static_assert(std::same_as<
              ex::completion_signatures_of_t<const dependent_leaf &, ex::env<>>,
              ex::completion_signatures<ex::set_value_t(int &)>>);
static_assert(std::same_as<ex::value_types_of_t<typed_leaf>,
                           std::variant<std::tuple<int>, std::tuple<>>>);
static_assert(
    std::same_as<ex::error_types_of_t<typed_leaf>, std::variant<int>>);
static_assert(std::same_as<ex::value_types_of_t<typed_leaf, ex::env<>,
                                                std::tuple, ex::detail::types>,
                           ex::detail::types<std::tuple<int &>, std::tuple<int>,
                                             std::tuple<>>>);
static_assert(ex::sends_stopped<typed_leaf>);
static_assert(!ex::sends_stopped<leaf>);
static_assert(!std::default_initializable<ex::value_types_of_t<no_value_leaf>>);
static_assert(std::same_as<ex::value_types_of_t<empty_value_leaf>,
                           std::variant<std::tuple<>>>);
static_assert(std::same_as<ex::completion_signatures_of_t<stoppable_leaf>,
                           ex::completion_signatures<ex::set_value_t(),
                                                     ex::set_stopped_t()>>);
static_assert(!ex::sends_stopped<stoppable_leaf>);
static_assert(ex::sender_in<move_only_leaf> && !ex::sender<move_only_leaf &>);
static_assert(std::same_as<ex::value_types_of_t<move_only_leaf>,
                           std::variant<std::tuple<std::unique_ptr<int>>>>);

struct probe_scheduler {
  using scheduler_concept = ex::scheduler_tag;
  int identity;
  constexpr bool operator==(const probe_scheduler &) const noexcept = default;

  constexpr leaf schedule() const noexcept { return {}; }

  constexpr ex::forward_progress_guarantee
  query(ex::get_forward_progress_guarantee_t) const noexcept {
    return ex::forward_progress_guarantee::weakly_parallel;
  }

  constexpr probe_scheduler
  query(const ex::get_completion_scheduler_t<ex::set_value_t> &tag)
      const noexcept {
    return {&tag == &ex::get_completion_scheduler<ex::set_value_t> ? identity
                                                                   : -1};
  }
};

template <class S>
concept has_zero_environment_error_scheduler = requires(const S &scheduler) {
  ex::get_completion_scheduler<ex::set_error_t>(scheduler);
};

struct missing_progress {
  using scheduler_concept = ex::scheduler_tag;
  constexpr leaf schedule() const noexcept { return {}; }
  bool operator==(const missing_progress &) const noexcept = default;
};

static_assert(ex::scheduler<probe_scheduler>);
static_assert(!ex::scheduler<missing_progress>);
static_assert(!has_zero_environment_error_scheduler<probe_scheduler>);
static_assert(ex::get_completion_scheduler<ex::set_error_t>(probe_scheduler{7},
                                                            ex::env<>{}) ==
              probe_scheduler{7});
static_assert(ex::get_completion_scheduler<ex::set_value_t>(probe_scheduler{
                  11}) == probe_scheduler{11});
static_assert(std::same_as<ex::schedule_result_t<probe_scheduler>, leaf>);
static_assert(noexcept(ex::get_forward_progress_guarantee(probe_scheduler{0})));

} // namespace

int main() {
  using namespace boost::ut;

  "connect does not start the operation"_test = [] {
    int result = 0;
    auto operation = ex::connect(leaf{}, integer_receiver{&result});

    expect(eq(result, 0)) << fatal;
    ex::start(operation);
    expect(eq(result, 42));
  };

  "dependent sender is recognized"_test = [] {
    expect(ex::dependent_sender<dependent_leaf>);
  };

  return cfg<override>.run();
}

namespace signature_test {

struct nonconstant {
  using sender_concept = ex::sender_tag;
  template <class Self, class... Env> static V get_completion_signatures() {
    return {};
  }
};

struct missing {
  using sender_concept = ex::sender_tag;
};

struct direct_awaiter {
  using sender_concept = ex::sender_tag;
  bool await_ready() const noexcept { return true; }
  void await_suspend(std::coroutine_handle<>) const noexcept {}
  int await_resume() const noexcept { return 1; }
};

struct overrides_awaiter : direct_awaiter {
  template <class Self, class... Env>
  static consteval int get_completion_signatures() {
    return 0;
  }
};

struct wrong_type_throw {
  using sender_concept = ex::sender_tag;
  template <class Self, class... Env>
  static consteval int get_completion_signatures() {
    if constexpr (sizeof...(Env) == 0)
      throw derived_dependency{};
    else
      return 0;
  }
};

struct foreign_other_throw {
  using sender_concept = ex::sender_tag;
  template <class Self, class... Env>
  static consteval V get_completion_signatures() {
    if constexpr (sizeof...(Env) == 0)
      throw 17;
    else
      return {};
  }
};

template <class S, class Env>
concept values_query = requires { typename ex::value_types_of_t<S, Env>; };

template <class S, class Env>
concept errors_query = requires { typename ex::error_types_of_t<S, Env>; };

template <class S, class Env>
concept stopped_query =
    requires { typename std::bool_constant<ex::sends_stopped<S, Env>>; };
struct receiving_int {
  using receiver_concept = ex::receiver_tag;
  void set_value(int) && noexcept;
};

struct wrong_receiver {
  using receiver_concept = ex::receiver_tag;
  void set_value() && noexcept;
};

template <class S, class R>
concept connectable = requires(S &&s, R &&r) {
  ex::connect(std::forward<S>(s), std::forward<R>(r));
};

template <class S, class... Env>
concept syntactic_query =
    requires { ex::get_completion_signatures<S, Env...>(); };

template <class A, class B> struct same_set;
template <class... A, class... B>
struct same_set<ex::completion_signatures<A...>,
                ex::completion_signatures<B...>> {
  template <class T, class... Ts>
  static constexpr bool contains = (std::same_as<T, Ts> || ...);
  static constexpr bool value =
      (contains<A, B...> && ...) && (contains<B, A...> && ...);
};

static_assert(exact_int<good> && exact_int<good, E>);
static_assert(!ex::dependent_sender<good>);
static_assert(ex::sender_in<dep, E> && !ex::sender_in<dep>);
static_assert(ex::dependent_sender<dep>);
static_assert(std::same_as<ex::completion_signatures_of_t<const dep &, E>,
                           ex::completion_signatures<ex::set_value_t(int &)>>);
static_assert(unusable<bad> && unusable<bad, E> && !ex::dependent_sender<bad>);
static_assert(unusable<nonconstant> && unusable<nonconstant, E> &&
              !ex::dependent_sender<nonconstant>);
static_assert(exact_int<fallback> &&
              unusable<fallback, E>);    // no fallback on bad selected member
static_assert(exact_int<fallback, int>); // int is queryable; one-env overload
                                         // constrained out
static_assert(ex::dependent_sender<missing> && unusable<missing, E>);
static_assert(!syntactic_query<good, E, E>);
static_assert(!alias_query<good, E, E>);
static_assert(std::same_as<ex::completion_signatures_of_t<leaf<>>, Empty>);
static_assert(!ex::dependent_sender<leaf<>>);
static_assert(ex::sender_in<direct_awaiter, E>);
static_assert(
    same_set<ex::completion_signatures_of_t<direct_awaiter, E>,
             ex::completion_signatures<ex::set_value_t(int),
                                       ex::set_error_t(std::exception_ptr),
                                       ex::set_stopped_t()>>::value);
static_assert(unusable<overrides_awaiter, E>); // selected static query wins
// A direct unevaluated expression is not an alias/SFINAE success criterion.
static_assert(ex::dependent_sender<relay<dep>>);
static_assert(unusable<relay<dep>> && exact_int<relay<dep>, E>);
static_assert(unusable<relay<bad>, E> && !ex::dependent_sender<relay<bad>>);
static_assert(exact_int<relay<good>, E> && constant_query<relay<good>, E>);
#if !defined(SCHED_FLOW_EXECUTION_STRICT_CXX26)
constexpr bool supports_throwing_queries = false;
#else
constexpr bool supports_throwing_queries = true;
#endif
static_assert(ex::dependent_sender<foreign_throw> == supports_throwing_queries);
static_assert(unusable<foreign_throw> && exact_int<foreign_throw, E>);
static_assert(!ex::dependent_sender<foreign_other_throw> &&
              unusable<foreign_other_throw>);
static_assert(ex::dependent_sender<wrong_type_throw> ==
              supports_throwing_queries);
static_assert(!ex::sender_in<wrong_type_throw, E>);
#if defined(SCHED_FLOW_EXECUTION_STRICT_CXX26)
consteval bool catch_foreign() {
  try {
    (void)ex::get_completion_signatures<foreign_throw>();
  } catch (const derived_dependency &) {
    return true;
  }

  return false;
}

consteval bool catch_other() {
  try {
    (void)ex::get_completion_signatures<foreign_other_throw>();
  } catch (int value) {
    return value == 17;
  }

  return false;
}
static_assert(catch_foreign() && catch_other());
#endif
#if defined(SCHED_FLOW_EXECUTION_CXX26_PACKS)
static_assert(!constant_query<dep> && !constant_query<bad>);
static_assert(!constant_query<relay<dep>> && !constant_query<relay<bad>>);
#else
static_assert(constant_query<dep> && constant_query<bad>);
#endif
static_assert(constant_query<leaf<>>); // empty signatures are not a failure
// Strict CHECKED-COMPLSIGS must have empty result type for rejected expression.
#if defined(SCHED_FLOW_EXECUTION_STRICT_CXX26)
static_assert(std::same_as<
              decltype(ex::get_completion_signatures<foreign_throw>()), Empty>);
static_assert(
    std::same_as<decltype(ex::get_completion_signatures<foreign_other_throw>()),
                 Empty>);
static_assert(std::same_as<
              decltype(ex::get_completion_signatures<nonconstant>()), Empty>);
#endif
using foreign_nested = decltype(ex::then(foreign_throw{}, to_long{}));
static_assert(ex::dependent_sender<foreign_nested> ==
              supports_throwing_queries);
static_assert(ex::sender_in<foreign_nested, E>);
static_assert(values_query<good, E> && errors_query<good, E> &&
              stopped_query<good, E>);
static_assert(!values_query<bad, E> && !errors_query<bad, E> &&
              !stopped_query<bad, E>);
static_assert(!values_query<relay<bad>, E> && !errors_query<relay<bad>, E> &&
              !stopped_query<relay<bad>, E>);
static_assert(
    std::same_as<ex::value_types_of_t<good, E>, std::variant<std::tuple<int>>>);
static_assert(!ex::sends_stopped<good, E>);
using just = decltype(ex::just(2));
static_assert(connectable<just, receiving_int> &&
              !connectable<just, wrong_receiver>);
static_assert(!connectable<bad, receiving_int> &&
              !connectable<relay<bad>, receiving_int>);

template <class S, bool Available, bool WithEnv, bool Dependent>
consteval bool check_category() {
  using Once = decltype(ex::then(std::declval<S>(), to_long{}));

  using Twice = decltype(ex::into_variant(std::declval<Once>()));

  static_assert(ex::sender_in<S> == Available &&
                ex::sender_in<S, E> == WithEnv);

  static_assert(alias_query<S> == Available && alias_query<S, E> == WithEnv);

#if defined(SCHED_FLOW_EXECUTION_CXX26_PACKS)
  static_assert(constant_query<S> == Available &&
                constant_query<S, E> == WithEnv);
#endif

  static_assert(values_query<S, E> == WithEnv &&
                errors_query<S, E> == WithEnv &&
                stopped_query<S, E> == WithEnv);

  static_assert(ex::dependent_sender<S> == Dependent);
  // Adaptors store a decayed child and forward an environment wrapper.
  constexpr bool forwarded =
      WithEnv || std::same_as<std::remove_cvref_t<S>, fallback>;

  static_assert(ex::sender_in<Once, E> == forwarded &&
                ex::sender_in<Twice, E> == forwarded);

  static_assert(ex::sender_in<Once> == Available &&
                ex::sender_in<Twice> == Available);

  static_assert(ex::dependent_sender<Once> == Dependent &&
                ex::dependent_sender<Twice> == Dependent);
  if constexpr (forwarded) {
    static_assert(
        std::same_as<ex::completion_signatures_of_t<Once, E>,
                     ex::completion_signatures<ex::set_value_t(long)>>);

    static_assert(
        std::same_as<ex::value_types_of_t<Twice, E>,
                     std::variant<std::tuple<std::variant<std::tuple<long>>>>>);
  }

  return true;
}

template <class S, bool A, bool B, bool D> consteval bool categories() {
  return check_category<S, A, B, D>() && check_category<S &, A, B, D>() &&
         check_category<const S &, A, B, D>() &&
         check_category<S &&, A, B, D>();
}
static_assert(categories<good, true, true, false>());
static_assert(categories<dep, false, true, true>());
static_assert(categories<missing, false, false, true>());
static_assert(categories<bad, false, false, false>());
static_assert(categories<nonconstant, false, false, false>());
static_assert(categories<fallback, true, false, false>());
static_assert(categories<relay<dep>, false, true, true>());
static_assert(categories<relay<bad>, false, false, false>());
static_assert(!ex::sender_in<decltype(ex::read_env(missing_query_t{})), E>);
} // namespace signature_test
