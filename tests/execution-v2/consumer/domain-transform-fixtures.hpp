#pragma once

#include "signature-fixtures.hpp"

namespace domain_transform_test {
namespace ex = flow::execution;
using signature_test::good;

template <class Domain> struct start_env {
  constexpr Domain query(ex::get_domain_t) const noexcept { return {}; }
};

template <class Domain> struct attributes {
  constexpr Domain query(ex::get_completion_domain_t<>) const noexcept {
    return {};
  }
};

template <class Domain> struct source : good {
  constexpr attributes<Domain> get_env() const noexcept { return {}; }
};

struct absent {};
struct deleted {
  void transform_sender(ex::start_t, good, const auto &) const = delete;
};
struct constrained {
  template <class S>
    requires std::integral<S>
  void transform_sender(ex::start_t, S, const auto &) const;
};

template <class S, class E>
concept transformable = requires(S &&sender, const E &env) {
  ex::transform_sender(std::forward<S>(sender), env);
};

template <class Result> struct bad_start {
  Result transform_sender(ex::start_t, good, const auto &) const noexcept;
};

struct bad_completion {
  int transform_sender(ex::set_value_t, const auto &,
                       const auto &) const noexcept;
};
struct recursive_completion {
  source<bad_completion> transform_sender(ex::set_value_t, const auto &,
                                          const auto &) const noexcept;
};

struct recursive_start {
  source<bad_completion> transform_sender(ex::start_t, good,
                                          const auto &) const noexcept;
  void transform_sender(ex::start_t, source<bad_completion>,
                        const auto &) const noexcept;
};

template <class Env> struct receiver {
  using receiver_concept = ex::receiver_tag;
  Env get_env() const noexcept;
  void set_value(int) && noexcept;
  void set_error(std::exception_ptr) && noexcept;
  void set_stopped() && noexcept;
};

template <class S, class E>
concept connectable = requires(S &&sender, receiver<E> destination) {
  ex::connect(std::forward<S>(sender), std::move(destination));
};

struct body_failure {
  template <class S> auto transform_sender(ex::start_t, S, const auto &) const {
    return typename S::missing_transform_result{};
  }
};

struct noexcept_failure {
  template <class S>
  good transform_sender(ex::start_t, S, const auto &) const
      noexcept(sizeof(typename S::missing_transform_exception) > 0);
};

} // namespace domain_transform_test
