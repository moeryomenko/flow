#pragma once

#include <flow/detail/execution/protocol.hpp>

#include <concepts>
#include <cstddef>
#include <functional>
#include <tuple>
#include <type_traits>
#include <utility>

namespace flow::execution {

namespace detail {

template <class T>
concept class_type = std::is_class_v<T> && std::same_as<std::decay_t<T>, T>;

struct closure_base {};

} // namespace detail

template <detail::class_type Derived>
struct sender_adaptor_closure : detail::closure_base {};

namespace detail {

template <class T>
concept adaptor_closure =
    class_type<std::remove_cvref_t<T>> && (!sender<std::remove_cvref_t<T>>) &&
    std::derived_from<std::remove_cvref_t<T>, closure_base> &&
    std::derived_from<std::remove_cvref_t<T>,
                      sender_adaptor_closure<std::remove_cvref_t<T>>>;

template <class Closure> struct branch_destination;

template <class Left, class Right>
class composed_closure
    : public sender_adaptor_closure<composed_closure<Left, Right>> {
  friend struct branch_destination<composed_closure>;

public:
  template <class L, class R>
  constexpr composed_closure(L &&left, R &&right) noexcept(
      std::is_nothrow_constructible_v<Left, L> &&
      std::is_nothrow_constructible_v<Right, R>)
      : left_(std::forward<L>(left)), right_(std::forward<R>(right)) {}

  template <class Self, class... S>
    requires(sender<S> && ...) && requires(Self &&self, S &&...source) {
      {
        std::forward_like<Self>(self.right_)(
            std::forward_like<Self>(self.left_)(std::forward<S>(source)...))
      } -> sender;
    }
  constexpr decltype(auto) operator()(this Self &&self, S &&...source) noexcept(
      noexcept(std::forward_like<Self>(self.right_)(
          std::forward_like<Self>(self.left_)(std::forward<S>(source)...)))) {
    return std::forward_like<Self>(self.right_)(
        std::forward_like<Self>(self.left_)(std::forward<S>(source)...));
  }

private:
  [[no_unique_address]] Left left_;
  [[no_unique_address]] Right right_;
};

template <class Tag, class... Data>
class bound_adaptor
    : public sender_adaptor_closure<bound_adaptor<Tag, Data...>> {
  friend struct branch_destination<bound_adaptor>;

public:
  template <class... A>
    requires(std::constructible_from<Data, A> && ...)
  constexpr explicit bound_adaptor(A &&...data) noexcept(
      (std::is_nothrow_constructible_v<Data, A> && ...))
      : data_(std::forward<A>(data)...) {}

  template <class Self, sender S>
    requires requires(Self &&self, S &&source) {
      std::forward<Self>(self).invoke(std::forward<S>(source),
                                      std::index_sequence_for<Data...>{});
    }
  constexpr decltype(auto) operator()(this Self &&self, S &&source) noexcept(
      noexcept(std::forward<Self>(self).invoke(
          std::forward<S>(source), std::index_sequence_for<Data...>{}))) {
    return std::forward<Self>(self).invoke(std::forward<S>(source),
                                           std::index_sequence_for<Data...>{});
  }

private:
  template <class Self, class S, std::size_t... I>
  constexpr auto
  invoke(this Self &&self, S &&source, std::index_sequence<I...>) noexcept(
      noexcept(Tag()(std::forward<S>(source),
                     std::get<I>(std::forward_like<Self>(self.data_))...)))
      -> decltype(Tag()(std::forward<S>(source),
                        std::get<I>(std::forward_like<Self>(self.data_))...)) {
    return Tag()(std::forward<S>(source),
                 std::get<I>(std::forward_like<Self>(self.data_))...);
  }

  [[no_unique_address]] std::tuple<Data...> data_;
};

template <class Tag, class... A>
constexpr auto bind_adaptor(A &&...data) noexcept(
    (std::is_nothrow_constructible_v<std::decay_t<A>, A> && ...)) {
  return bound_adaptor<Tag, std::decay_t<A>...>{std::forward<A>(data)...};
}

template <class Tag, class Data, class... Children> class sender_expression {
public:
  using sender_concept = sender_tag;
  using expression_tag = Tag;
  static constexpr std::size_t child_count = sizeof...(Children);

  template <class D, class... C>
    requires std::constructible_from<std::tuple<Data, Children...>, D, C...>
  constexpr explicit sender_expression(D &&data, C &&...children) noexcept(
      std::is_nothrow_constructible_v<std::tuple<Data, Children...>, D, C...>)
      : members_(std::forward<D>(data), std::forward<C>(children)...) {}

  template <std::size_t I, class Self>
  constexpr decltype(auto) get(this Self &&self) noexcept {
    return std::get<I>(std::forward_like<Self>(self.members_));
  }

  constexpr decltype(auto) get_env() const noexcept {
    if constexpr (requires { Tag::get_attrs(*this); }) {
      return Tag::get_attrs(*this);
    } else if constexpr (sizeof...(Children) == 1) {
      using E = decltype(execution::get_env(get<1>()));
      return forwarding_env<E>{execution::get_env(get<1>())};
    } else {
      return env<>{};
    }
  }

  template <class Self, class... E>
    requires requires { Tag::template signatures<Self, E...>(); }
  static consteval auto get_completion_signatures() {
    return Tag::template signatures<Self, E...>();
  }

  template <class Self, receiver R>
    requires requires(Self &&self, R &&destination) {
      Tag::connect(std::forward<Self>(self), std::forward<R>(destination));
    }
  constexpr decltype(auto) connect(this Self &&self, R &&destination) noexcept(
      noexcept(Tag::connect(std::forward<Self>(self),
                            std::forward<R>(destination)))) {
    return Tag::connect(std::forward<Self>(self), std::forward<R>(destination));
  }

private:
  [[no_unique_address]] std::tuple<Data, Children...> members_;
};

template <class A>
concept movable_value = std::move_constructible<std::decay_t<A>> &&
                        std::constructible_from<std::decay_t<A>, A> &&
                        (!std::is_array_v<std::remove_reference_t<A>>);

template <class Tag, movable_value D, sender... C>
constexpr auto make_sender(D &&data, C &&...children) noexcept(
    std::is_nothrow_constructible_v<
        sender_expression<Tag, std::decay_t<D>, std::decay_t<C>...>, D, C...>) {
  return sender_expression<Tag, std::decay_t<D>, std::decay_t<C>...>{
      std::forward<D>(data), std::forward<C>(children)...};
}

} // namespace detail

template <sender S, detail::adaptor_closure C>
  requires requires(S &&source, C &&closure) {
    { std::forward<C>(closure)(std::forward<S>(source)) } -> sender;
  }
constexpr decltype(auto) operator|(S &&source, C &&closure) noexcept(
    noexcept(std::forward<C>(closure)(std::forward<S>(source)))) {
  return std::forward<C>(closure)(std::forward<S>(source));
}

template <detail::adaptor_closure L, detail::adaptor_closure R>
  requires std::constructible_from<std::decay_t<L>, L> &&
           std::constructible_from<std::decay_t<R>, R>
constexpr auto operator|(L &&left, R &&right) noexcept(
    std::is_nothrow_constructible_v<std::decay_t<L>, L> &&
    std::is_nothrow_constructible_v<std::decay_t<R>, R>) {
  return detail::composed_closure<std::decay_t<L>, std::decay_t<R>>{
      std::forward<L>(left), std::forward<R>(right)};
}

} // namespace flow::execution
