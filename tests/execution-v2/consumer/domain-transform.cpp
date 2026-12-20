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

} // namespace domain_transform_test

int main() { domain_transform_test::check_elision(); }
