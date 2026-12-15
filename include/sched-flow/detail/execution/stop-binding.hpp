#pragma once

#include <sched-flow/detail/execution/queries.hpp>

#include <memory>
#include <optional>
#include <utility>

namespace sched_flow::v2::execution::detail {

template <class Source> struct task_stop_request {
  std::shared_ptr<Source> source;
  void operator()() const noexcept {
    auto active = source;
    active->request_stop();
  }
};

template <class Source>
using task_stop_token_t = decltype(std::declval<const Source &>().get_token());

template <class Source, class Token>
concept task_stop_bindable =
    requires { typename task_stop_token_t<Source>; } &&
    (std::same_as<Token, task_stop_token_t<Source>> ||
     ((std::default_initializable<task_stop_token_t<Source>> ||
       std::constructible_from<Source, nostopstate_t>) &&
      (unstoppable_token<Token> ||
       (!unstoppable_token<task_stop_token_t<Source>> &&
        std::default_initializable<Source> && requires {
          requires std::constructible_from<
              stop_callback_for_t<Token, task_stop_request<Source>>, Token,
              task_stop_request<Source>>;
        }))));

template <class Source, class E>
concept task_stop_environment = requires { typename stop_token_of_t<E>; } &&
                                task_stop_bindable<Source, stop_token_of_t<E>>;

template <class Source, class Alloc>
std::shared_ptr<Source> inactive_task_stop_source(const Alloc &allocator) {
  if constexpr (!std::default_initializable<task_stop_token_t<Source>>) {
    return std::allocate_shared<Source>(allocator, nostopstate);
  } else {
    return {};
  }
}

template <class Source>
task_stop_token_t<Source>
bound_task_stop_token(const std::shared_ptr<Source> &source) {
  if constexpr (std::default_initializable<task_stop_token_t<Source>>) {
    if (!source) {
      return {};
    }
  }

  return std::as_const(*source).get_token();
}

struct task_stop_source_factory_t {};
inline constexpr task_stop_source_factory_t task_stop_source_factory{};

template <class Source, class Token,
          bool Direct = std::same_as<Token, task_stop_token_t<Source>>,
          bool Never = unstoppable_token<Token>>
class task_stop_binding;

template <class Source, class Token, bool Never>
class task_stop_binding<Source, Token, true, Never> {
public:
  template <class Alloc = std::allocator<Source>>
  explicit task_stop_binding(const Token &token, const Alloc & = {}) noexcept
      : token_(token) {}
  template <class Factory>
    requires std::same_as<Source, inplace_stop_source>
  task_stop_binding(const Token &token, task_stop_source_factory_t,
                    Factory &&) noexcept
      : token_(token) {}
  Token token() const noexcept { return token_; }
  std::shared_ptr<Source> retain_source() const noexcept { return {}; }
  void detach() noexcept {}

private:
  Token token_;
};

template <class Source, class Token>
class task_stop_binding<Source, Token, false, true> {
public:
  template <class Alloc = std::allocator<Source>>
  explicit task_stop_binding(Token, const Alloc &allocator = {})
      : source_(inactive_source(allocator)), token_(initial_token(source_)) {}
  template <class Factory>
    requires std::same_as<Source, inplace_stop_source>
  task_stop_binding(const Token &, task_stop_source_factory_t,
                    Factory &&) noexcept
      : source_{}, token_{} {}
  task_stop_token_t<Source> token() const noexcept { return token_; }
  std::shared_ptr<Source> retain_source() const noexcept {
    if constexpr (std::default_initializable<task_stop_token_t<Source>>) {
      return {};
    } else {
      return source_;
    }
  }
  void detach() noexcept {}

private:
  struct empty_storage {};
  static auto inactive_source(const auto &allocator) {
    if constexpr (std::default_initializable<task_stop_token_t<Source>>) {
      return empty_storage{};
    } else {
      return inactive_task_stop_source<Source>(allocator);
    }
  }

  static task_stop_token_t<Source> initial_token(const auto &source) {
    if constexpr (std::default_initializable<task_stop_token_t<Source>>) {
      return {};
    } else {
      return bound_task_stop_token(source);
    }
  }

  [[no_unique_address]] decltype(inactive_source(
      std::allocator<Source>{})) source_;
  [[no_unique_address]] task_stop_token_t<Source> token_;
};

template <class Source, class Token>
class task_stop_binding<Source, Token, false, false> {
  using Request = task_stop_request<Source>;
  using Callback = stop_callback_for_t<Token, Request>;

public:
  template <class Alloc = std::allocator<Source>>
  explicit task_stop_binding(Token token, const Alloc &allocator = {})
      : task_stop_binding(
            token, token.stop_possible(),
            [&allocator] { return std::allocate_shared<Source>(allocator); },
            [&allocator] {
              return inactive_task_stop_source<Source>(allocator);
            }) {}

  // The erased scheduler knows the allocator type; this binding knows Token.
  // The factory is used synchronously and never stored in the binding.
  template <class Factory>
    requires std::same_as<Source, inplace_stop_source>
  task_stop_binding(Token token, task_stop_source_factory_t, Factory &&factory)
      : task_stop_binding(token, token.stop_possible(),
                          std::forward<Factory>(factory),
                          [] { return std::shared_ptr<Source>{}; }) {}

  task_stop_token_t<Source> token() const noexcept { return token_; }
  std::shared_ptr<Source> retain_source() const noexcept { return source_; }
  void detach() noexcept { callback_.reset(); }

private:
  template <class Active, class Inactive>
  task_stop_binding(Token &token, bool forward, Active &&active,
                    Inactive &&inactive)
      : source_(forward ? std::forward<Active>(active)()
                        : std::forward<Inactive>(inactive)()),
        token_(bound_task_stop_token(source_)) {
    if (forward) {
      callback_.emplace(std::move(token), Request{source_});
    }
  }

  std::shared_ptr<Source> source_;
  task_stop_token_t<Source> token_;
  std::optional<Callback> callback_;
};

} // namespace sched_flow::v2::execution::detail
