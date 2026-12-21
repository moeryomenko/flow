#include "domain-transform-fixtures.hpp"

namespace domain_transform_test {
namespace sig = signature_test;

template <class Domain>
constexpr bool default_result =
    std::same_as<decltype(ex::transform_sender(good{}, start_env<Domain>{})),
                 good>;

static_assert(default_result<absent>);
static_assert(default_result<deleted>);
static_assert(default_result<constrained>);
static_assert(std::same_as<decltype(ex::transform_sender(std::declval<good &>(),
                                                         sig::E{})),
                           good &>);
static_assert(std::same_as<decltype(ex::transform_sender(
                               std::declval<const good &>(), sig::E{})),
                           const good &>);

struct move_only : good {
  move_only() = default;
  move_only(move_only &&) = default;
};
static_assert(
    std::same_as<decltype(ex::transform_sender(move_only{}, sig::E{})),
                 move_only>);
static_assert(noexcept(ex::transform_sender(move_only{}, sig::E{})));
static_assert(std::same_as<ex::completion_signatures_of_t<sig::leaf<>, sig::E>,
                           sig::Empty>);
static_assert(sig::exact_int<good> && sig::exact_int<good, sig::E>);

template <bool Throws> struct middle_step {
  template <class S>
  constexpr good transform_sender(ex::set_value_t, S &&, const auto &) const
      noexcept(!Throws) {
    return {};
  }
};

template <bool FirstThrows, bool MiddleThrows> struct first_step {
  template <class S>
  constexpr source<middle_step<MiddleThrows>>
  transform_sender(ex::set_value_t, S &&, const auto &) const
      noexcept(!FirstThrows) {
    return {};
  }
};

template <bool Throws> struct last_step {
  constexpr good transform_sender(ex::start_t, good &&, const auto &) const
      noexcept(!Throws) {
    return {};
  }
};

template <bool FirstThrows, bool MiddleThrows, bool LastThrows>
constexpr bool chain_nothrow = noexcept(
    ex::transform_sender(source<first_step<FirstThrows, MiddleThrows>>{},
                         start_env<last_step<LastThrows>>{}));

static_assert(chain_nothrow<false, false, false>);
static_assert(!chain_nothrow<true, false, false>);
static_assert(!chain_nothrow<false, true, false>);
static_assert(!chain_nothrow<false, false, true>);

struct move_sensitive : good {
  move_sensitive() = default;
  move_sensitive(move_sensitive &&) noexcept(false);
};

struct frozen_env;
struct eliding_start {
  constexpr move_sensitive transform_sender(ex::start_t, good &&,
                                            const frozen_env &) const noexcept {
    return {};
  }
  constexpr move_sensitive transform_sender(ex::start_t, move_sensitive &&,
                                            const frozen_env &) const noexcept {
    return {};
  }
};

struct frozen_env {
  frozen_env() = default;
  frozen_env(frozen_env &&) = delete;
  constexpr eliding_start query(ex::get_domain_t) const noexcept { return {}; }
};

static_assert(noexcept(ex::transform_sender(good{}, frozen_env{})));

struct forwarded {
  using sender_concept = ex::sender_tag;
};

struct forwarding_env;
struct forwarding_start {
  constexpr move_only &
  transform_sender(ex::start_t, good &&,
                   const forwarding_env &env) const noexcept;
  constexpr forwarded transform_sender(ex::start_t, move_only &,
                                       const forwarding_env &) const noexcept {
    return {};
  }
};

struct forwarding_env {
  move_only &child;

  constexpr forwarding_start query(ex::get_domain_t) const noexcept {
    return {};
  }
};

constexpr move_only &
forwarding_start::transform_sender(ex::start_t, good &&,
                                   const forwarding_env &env) const noexcept {
  return env.child;
}

static_assert(std::same_as<decltype(ex::transform_sender(
                               good{}, std::declval<forwarding_env>())),
                           forwarded>);

struct xvalue_env;
struct xvalue_start {
  template <class S>
    requires std::same_as<S, good>
  constexpr move_sensitive &&
  transform_sender(ex::start_t, S &&, const xvalue_env &env) const noexcept;
};

struct xvalue_env {
  move_sensitive &child;

  constexpr xvalue_start query(ex::get_domain_t) const noexcept { return {}; }
};

template <class S>
  requires std::same_as<S, good>
constexpr move_sensitive &&
xvalue_start::transform_sender(ex::start_t, S &&,
                               const xvalue_env &env) const noexcept {
  return std::move(env.child);
}

static_assert(std::same_as<decltype(ex::transform_sender(
                               good{}, std::declval<xvalue_env>())),
                           move_sensitive>);
static_assert(!noexcept(ex::transform_sender(good{},
                                             std::declval<xvalue_env>())));

void check_elision() {
  [[maybe_unused]] auto result = ex::transform_sender(good{}, frozen_env{});
}

struct to_sender {
  auto operator()(int) const { return ex::just(42); }
};

static_assert(
    ex::sender_in<decltype(ex::then(good{}, sig::to_long{})), sig::E>);
static_assert(
    ex::sender_in<decltype(ex::let_value(good{}, to_sender{})), sig::E>);
static_assert(ex::sender_in<decltype(ex::when_all(good{}, good{})), sig::E>);
static_assert(connectable<decltype(ex::just(42)), sig::E>);

static_assert(!transformable<good, start_env<bad_start<int>>>);
static_assert(
    std::same_as<decltype(ex::default_domain::transform_sender(
                     ex::start_t{}, good{}, start_env<bad_start<int>>{})),
                 good>);
static_assert(!transformable<good, start_env<bad_start<void>>>);
static_assert(sig::unusable<good, start_env<bad_start<int>>>);
static_assert(sig::unusable<good, start_env<bad_start<void>>>);
static_assert(!connectable<good, start_env<bad_start<int>>>);
static_assert(!transformable<source<recursive_completion>, sig::E>);
static_assert(sig::unusable<source<recursive_completion>, sig::E>);
static_assert(!transformable<good, start_env<recursive_start>>);
static_assert(sig::unusable<good, start_env<recursive_start>>);

using rejected = source<recursive_completion>;

static_assert(
    sig::unusable<decltype(ex::then(rejected{}, sig::to_long{})), sig::E>);
static_assert(
    sig::unusable<decltype(ex::let_value(rejected{}, to_sender{})), sig::E>);
static_assert(
    sig::unusable<decltype(ex::when_all(rejected{}, good{})), sig::E>);
static_assert(!connectable<rejected, sig::E>);

template <class Result> struct fixed_point_domain {
  constexpr Result transform_sender(ex::start_t, good &&,
                                    const auto &environment) const noexcept {
    ++environment.calls;
    return static_cast<Result>(environment.value);
  }
};

template <class Result> struct fixed_point_environment {
  good &value;
  int &calls;

  constexpr fixed_point_domain<Result> query(ex::get_domain_t) const noexcept {
    return {};
  }
};

template <class Result> constexpr bool check_fixed_point() {
  good value;

  int calls = 0;
  const fixed_point_environment<Result> environment{value, calls};

  static_assert(
      std::same_as<decltype(ex::transform_sender(good{}, environment)),
                   Result>);
  if constexpr (std::is_reference_v<Result>) {
    auto &&result = ex::transform_sender(good{}, environment);
    return &result == &value && calls == 1;
  } else {
    (void)ex::transform_sender(good{}, environment);
    return calls == 1;
  }
}

static_assert(check_fixed_point<good &>());
static_assert(check_fixed_point<const good &>());
static_assert(check_fixed_point<good &&>());
static_assert(check_fixed_point<good>());

struct recover_completion;

struct bridge {
  explicit constexpr bridge(int number) noexcept : value(number) {}
  bridge(bridge &&) = delete;

  constexpr attributes<recover_completion> get_env() const noexcept {
    return {};
  }

  int value;
};

struct recover_completion {
  constexpr auto transform_sender(ex::set_value_t, bridge &&item,
                                  const sig::E &) const noexcept {
    return ex::just(item.value);
  }
};

struct make_bridge {
  constexpr bridge transform_sender(ex::set_value_t, const auto &,
                                    const sig::E &) const noexcept {
    return bridge(42);
  }
};

struct completion_source : good {
  int *query_count;

  attributes<make_bridge> get_env() const noexcept {
    ++*query_count;
    return {};
  }
};

struct bridge_tag {
  constexpr bridge transform_sender(ex::set_value_t, const auto &,
                                    const sig::E &) const noexcept {
    return bridge(42);
  }
};

struct tagged_bridge_source {
  using sender_concept = ex::sender_tag;
  bridge_tag tag;
  int data;
};

struct recover_start {
  constexpr bridge transform_sender(ex::start_t, good,
                                    const auto &) const noexcept {
    return bridge(42);
  }

  constexpr auto transform_sender(ex::start_t, bridge &&item,
                                  const auto &) const noexcept {
    return ex::just(item.value);
  }
};

struct counted_start_environment {
  int *query_count;

  recover_start query(ex::get_domain_t) const noexcept {
    ++*query_count;
    return {};
  }
};

template <class E> struct value_receiver {
  using receiver_concept = ex::receiver_tag;
  E environment;
  int *value;

  constexpr const E &get_env() const noexcept { return environment; }
  constexpr void set_value(int result) && noexcept { *value = result; }
};

static_assert(!ex::sender<bridge>);
static_assert(sig::exact_int<completion_source, sig::E>);
static_assert(sig::exact_int<tagged_bridge_source, sig::E>);
static_assert(sig::exact_int<good, counted_start_environment>);

bool check_recovered_senders() {
  int queries = 0;

  int completion = 0;

  int tagged = 0;

  int start = 0;

  auto a = ex::connect(completion_source{{}, &queries},
                       value_receiver{sig::E{}, &completion});
  auto b =
      ex::connect(tagged_bridge_source{}, value_receiver{sig::E{}, &tagged});
  auto c = ex::connect(
      good{}, value_receiver{counted_start_environment{&queries}, &start});

  ex::start(a);
  ex::start(b);
  ex::start(c);

  return queries == 0 && completion == 42 && tagged == 42 && start == 42;
}

struct scalar_start {
  constexpr int transform_sender(ex::start_t, good,
                                 const auto &) const noexcept {
    return 17;
  }

  constexpr int transform_sender(ex::start_t, int result,
                                 const auto &) const noexcept {
    return result + 1;
  }
};

using scalar_env = start_env<scalar_start>;
static_assert(ex::transform_sender(good{}, scalar_env{}) == 18);
static_assert(noexcept(ex::transform_sender(good{}, scalar_env{})));
static_assert(!ex::sender_in<int, scalar_env>);
static_assert(!ex::sender_in<good, scalar_env>);
static_assert(!connectable<good, scalar_env>);

struct borrow_completion;

struct owner {
  explicit constexpr owner(bool &flag) noexcept : alive(flag) { alive = true; }
  owner(owner &&) = delete;
  constexpr ~owner() { alive = false; }

  constexpr attributes<borrow_completion> get_env() const noexcept {
    return {};
  }

  bool &alive;
  int value = 42;
};

struct fixed_borrow_completion;

struct final_borrow {
  bool &alive;
  const int &value;

  constexpr attributes<fixed_borrow_completion> get_env() const noexcept {
    return {};
  }
};

struct fixed_borrow_completion {
  constexpr final_borrow transform_sender(ex::set_value_t, final_borrow &&item,
                                          const auto &) const noexcept {
    return item;
  }
};

struct borrow_completion {
  constexpr final_borrow transform_sender(ex::set_value_t, owner &&item,
                                          const auto &) const noexcept {
    return {item.alive, item.value};
  }
};

struct borrow_owner;

struct lifetime_environment {
  bool &alive;

  constexpr borrow_owner query(ex::get_domain_t) const noexcept;
};

struct make_owner {
  constexpr owner
  transform_sender(ex::set_value_t, const auto &,
                   const lifetime_environment &env) const noexcept {
    return owner(env.alive);
  }
};

struct borrow_owner {
  constexpr int transform_sender(ex::start_t, final_borrow &&item,
                                 const lifetime_environment &) const noexcept {
    return item.alive ? item.value : 0;
  }

  constexpr int transform_sender(ex::start_t, int value,
                                 const lifetime_environment &) const noexcept {
    return value;
  }
};

constexpr borrow_owner
lifetime_environment::query(ex::get_domain_t) const noexcept {
  return {};
}
constexpr bool check_completion_lifetime() {
  bool alive = false;
  const lifetime_environment env{alive};

  source<make_owner> input;
  const auto literal = borrow_owner().transform_sender(
      ex::start_t{},
      borrow_owner().transform_sender(
          ex::start_t{},
          fixed_borrow_completion().transform_sender(
              ex::set_value_t{},
              borrow_completion().transform_sender(
                  ex::set_value_t{},
                  make_owner().transform_sender(ex::set_value_t{}, input, env),
                  env),
              env),
          env),
      env);

  return !alive && ex::transform_sender(input, env) == literal && !alive &&
         literal == 42;
}

static_assert(check_completion_lifetime());

struct start_lifetime;

struct start_lifetime_environment {
  bool &alive;
  constexpr start_lifetime query(ex::get_domain_t) const noexcept;
};

struct start_lifetime {
  constexpr owner
  transform_sender(ex::start_t, good,
                   const start_lifetime_environment &env) const noexcept {
    return owner(env.alive);
  }

  constexpr final_borrow transform_sender(ex::start_t, owner &&item,
                                          const auto &) const noexcept {
    return {item.alive, item.value};
  }

  constexpr int transform_sender(ex::start_t, final_borrow &&item,
                                 const auto &) const noexcept {
    return item.alive ? item.value : 0;
  }

  constexpr int transform_sender(ex::start_t, int result,
                                 const auto &) const noexcept {
    return result;
  }
};

constexpr start_lifetime
start_lifetime_environment::query(ex::get_domain_t) const noexcept {
  return {};
}

constexpr bool check_start_lifetime() {
  bool alive = false;
  const start_lifetime_environment env{alive};

  return ex::transform_sender(good{}, env) == 42 && !alive;
}

static_assert(check_start_lifetime());

struct consume_throwing;

struct throwing_intermediate {
  ~throwing_intermediate() noexcept(false) { throw 42; }

  attributes<consume_throwing> get_env() const noexcept { return {}; }
};

struct consume_throwing {
  good transform_sender(ex::set_value_t, throwing_intermediate &&,
                        const sig::E &) const noexcept {
    return {};
  }
};

struct produce_throwing {
  throwing_intermediate transform_sender(ex::set_value_t, const auto &,
                                         const sig::E &) const noexcept {
    return {};
  }
};

static_assert(!noexcept(ex::transform_sender(source<produce_throwing>{},
                                             sig::E{})));

bool check_throwing_destructor() {
  try {
    (void)ex::transform_sender(source<produce_throwing>{}, sig::E{});
  } catch (int value) {
    return value == 42;
  }

  return false;
}

template <int Remaining> struct stage : good {};

struct count_down {
  template <int Remaining>
  constexpr auto transform_sender(ex::start_t, stage<Remaining> &&,
                                  const auto &) const noexcept
      -> stage<(Remaining == 0 ? 0 : Remaining - 1)> {
    return {};
  }
};

template <int Steps>
using counted_result =
    decltype(ex::transform_sender(stage<Steps - 2>{}, start_env<count_down>{}));

static_assert(std::same_as<counted_result<17>, stage<0>>);
static_assert(std::same_as<counted_result<32>, stage<0>>);
static_assert(std::same_as<counted_result<64>, stage<0>>);

struct cycle {
  constexpr stage<1> transform_sender(ex::start_t, stage<0> &&,
                                      const auto &) const noexcept {
    return {};
  }
  constexpr stage<0> transform_sender(ex::start_t, stage<1> &&,
                                      const auto &) const noexcept {
    return {};
  }
};

static_assert(!transformable<stage<0>, start_env<cycle>>);

} // namespace domain_transform_test

int main() {
  domain_transform_test::check_elision();

  const bool passed = domain_transform_test::check_recovered_senders() &&
                      domain_transform_test::check_completion_lifetime() &&
                      domain_transform_test::check_start_lifetime() &&
                      domain_transform_test::check_throwing_destructor();

  return passed ? 0 : 1;
}
