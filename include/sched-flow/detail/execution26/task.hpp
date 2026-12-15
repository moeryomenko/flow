#pragma once

#include <sched-flow/detail/execution26/task-scheduler.hpp>

#include <array>
#include <concepts>
#include <coroutine>
#include <cstddef>
#include <exception>
#include <functional>
#include <limits>
#include <memory>
#include <new>
#include <optional>
#include <tuple>
#include <type_traits>
#include <utility>

namespace sched_flow::execution26 {

template <class E> struct with_error {
  E error;
};

namespace detail {

template <class E, class = void> struct task_allocator {
  using type = std::allocator<std::byte>;
};
template <class E>
struct task_allocator<E, std::void_t<typename E::allocator_type>> {
  using type = typename E::allocator_type;
};
template <class E, class = void> struct task_start_scheduler {
  using type = task_scheduler;
};
template <class E>
struct task_start_scheduler<E, std::void_t<typename E::start_scheduler_type>> {
  using type = typename E::start_scheduler_type;
};
template <class E, class = void> struct task_stop_source {
  using type = inplace_stop_source;
};
template <class E>
struct task_stop_source<E, std::void_t<typename E::stop_source_type>> {
  using type = typename E::stop_source_type;
};
template <class E, class = void> struct task_errors {
  using type = exception_signature;
};
template <class E> struct task_errors<E, std::void_t<typename E::error_types>> {
  using type = typename E::error_types;
};
template <class E, class R, class = void> struct task_own_environment {
  using type = env<>;
};
template <class E, class R>
struct task_own_environment<
    E, R, std::void_t<typename E::template env_type<env_of_t<R>>>> {
  using type = typename E::template env_type<env_of_t<R>>;
};

template <class T> struct task_result {
  std::optional<T> value;

  template <class V> void store(V &&result) {
    value.emplace(std::forward<V>(result));
  }
  T &&take() noexcept { return std::move(*value); }
};

template <class T>
  requires std::is_reference_v<T>
struct task_result<T> {
  std::remove_reference_t<T> *value = nullptr;

  void store(T result) noexcept { value = std::addressof(result); }
  T take() noexcept { return static_cast<T>(*value); }
};

template <> struct task_result<void> {};

template <class T, class Promise> struct task_return {
  template <class V = T>
    requires std::constructible_from<T, V>
  void return_value(V &&value) {
    static_cast<Promise *>(this)->state_->result.store(std::forward<V>(value));
  }
};

template <class Promise> struct task_return<void, Promise> {
  void return_void() const noexcept {}
};

template <class E, class Sigs> struct task_error_choice;
template <class E, class... Errors>
struct task_error_choice<E, completion_signatures<set_error_t(Errors)...>> {
  static consteval std::size_t index() {
    constexpr std::array<bool, sizeof...(Errors)> matches{
        std::is_convertible_v<E, Errors>...};

    static_assert(
        (0u + ... + static_cast<unsigned>(std::is_convertible_v<E, Errors>)) ==
            1,
        "with_error requires exactly one convertible task error type");
    for (std::size_t i = 0; i != matches.size(); ++i) {
      if (matches[i]) {
        return i;
      }
    }

    std::unreachable();
  }

  static constexpr auto selected = index();
  using type = std::tuple_element_t<selected, std::tuple<Errors...>>;
};

template <class Sigs> inline constexpr bool all_task_errors = false;
template <class... Errors>
inline constexpr bool
    all_task_errors<completion_signatures<set_error_t(Errors)...>> = true;

template <class Source> struct task_stop_request {
  std::shared_ptr<Source> source;
  void operator()() const noexcept {
    auto active = source;
    active->request_stop();
  }
};

template <class Source>
using task_stop_token_t = decltype(std::declval<Source &>().get_token());

template <class Source, class Token,
          bool Direct = std::same_as<Token, task_stop_token_t<Source>>,
          bool Never = unstoppable_token<Token>>
class task_stop_binding;

template <class Source, class Token, bool Never>
class task_stop_binding<Source, Token, true, Never> {
public:
  explicit task_stop_binding(Token token) noexcept : token_(std::move(token)) {}
  Token token() const noexcept { return token_; }
  void detach() noexcept {}

private:
  Token token_;
};

template <class Source, class Token>
class task_stop_binding<Source, Token, false, true> {
public:
  explicit task_stop_binding(Token) noexcept {}
  task_stop_token_t<Source> token() const noexcept { return {}; }
  void detach() noexcept {}
};

template <class Source, class Token>
class task_stop_binding<Source, Token, false, false> {
  using Request = task_stop_request<Source>;
  using Callback = stop_callback_for_t<Token, Request>;

public:
  explicit task_stop_binding(Token token) {
    if (token.stop_possible()) {
      source_ = std::make_shared<Source>();
      callback_.emplace(std::move(token), Request{source_});
    }
  }

  task_stop_token_t<Source> token() const noexcept {
    return source_ ? source_->get_token() : task_stop_token_t<Source>{};
  }
  void detach() noexcept { callback_.reset(); }

private:
  std::shared_ptr<Source> source_;
  std::optional<Callback> callback_;
};

class task_frame {
  struct alignas(__STDCPP_DEFAULT_NEW_ALIGNMENT__) word {
    std::byte bytes[__STDCPP_DEFAULT_NEW_ALIGNMENT__];
  };

  struct record {
    void (*deallocate)(record &, word *) noexcept;
    void *allocator;
    std::size_t words;
  };

  static auto header_offset(std::size_t size) noexcept {
    return (size + alignof(record) - 1) & ~(alignof(record) - 1);
  }

public:
  template <class Alloc>
  static void *allocate(std::size_t size, const Alloc &allocator) {
    using Storage =
        typename std::allocator_traits<Alloc>::template rebind_alloc<word>;

    using Traits = std::allocator_traits<Storage>;

    static_assert(std::same_as<typename Traits::pointer, word *>);

    constexpr auto overhead = alignof(record) + sizeof(record) +
                              sizeof(Storage) + alignof(Storage) + sizeof(word);
    if (size > std::numeric_limits<std::size_t>::max() - overhead) {
      throw std::bad_alloc{};
    }

    const auto offset = header_offset(size);
    const auto bytes =
        offset + sizeof(record) + sizeof(Storage) + alignof(Storage) - 1;
    const auto words = (bytes + sizeof(word) - 1) / sizeof(word);
    Storage storage(allocator);
    auto *memory = Traits::allocate(storage, words);
    auto *header = reinterpret_cast<std::byte *>(memory) + offset;
    void *location = header + sizeof(record);
    auto space = words * sizeof(word) - offset - sizeof(record);
    std::align(alignof(Storage), sizeof(Storage), location, space);
    try {
      std::construct_at(static_cast<Storage *>(location), storage);
    } catch (...) {
      Traits::deallocate(storage, memory, words);
      throw;
    }

    std::construct_at(
        reinterpret_cast<record *>(header),
        record{[](record &metadata, word *pointer) noexcept {
                 auto *retained = static_cast<Storage *>(metadata.allocator);
                 Storage reclaim(std::move(*retained));
                 std::destroy_at(retained);
                 Traits::deallocate(reclaim, pointer, metadata.words);
               },
               location, words});

    return memory;
  }

  static void deallocate(void *pointer, std::size_t size) noexcept {
    auto *header = static_cast<std::byte *>(pointer) + header_offset(size);
    auto &metadata = *std::launder(reinterpret_cast<record *>(header));

    metadata.deallocate(metadata, static_cast<word *>(pointer));
  }
};

} // namespace detail

template <class T = void, class Environment = env<>> class task {
  static_assert(std::is_void_v<T> || std::is_reference_v<T> ||
                (std::is_object_v<T> && !std::is_array_v<T> &&
                 std::same_as<std::remove_cv_t<T>, T>));
  static_assert(detail::class_type<Environment>);

public:
  using sender_concept = sender_tag;
  using allocator_type = typename detail::task_allocator<Environment>::type;
  using start_scheduler_type =
      typename detail::task_start_scheduler<Environment>::type;
  using stop_source_type = typename detail::task_stop_source<Environment>::type;
  using stop_token_type =
      decltype(std::declval<stop_source_type &>().get_token());
  using error_types = typename detail::task_errors<Environment>::type;

  static_assert(scheduler<start_scheduler_type> &&
                detail::all_task_errors<error_types>);

private:
  struct state_base;
  using error_delivery = void (*)(state_base &, const volatile void *) noexcept;
  using error_list = detail::signature_list<error_types>::type;

  struct state_base {
    std::optional<start_scheduler_type> scheduler;
    const Environment *environment;
    const allocator_type *allocator;
    stop_token_type (*stop_token)(const state_base &) noexcept;
    void (*finalize)(state_base &) noexcept;
    void (*stop)(state_base &) noexcept;
    const error_delivery *errors;
    detail::task_result<T> result;
    std::exception_ptr exception;
  };

  struct promise_environment {
    const state_base *state;
    start_scheduler_type query(get_start_scheduler_t) const noexcept {
      return *state->scheduler;
    }
    allocator_type query(get_allocator_t) const noexcept {
      return *state->allocator;
    }
    stop_token_type query(get_stop_token_t) const noexcept {
      return state->stop_token(*state);
    }

    template <detail::forwarding_query_type Q, class... A>
      requires(!std::same_as<Q, get_start_scheduler_t> &&
               !std::same_as<Q, get_allocator_t> &&
               !std::same_as<Q, get_stop_token_t> &&
               detail::has_query<Environment, Q, A...>)
    decltype(auto) query(const Q &tag, A &&...args) const noexcept(
        noexcept(state->environment->query(tag, std::forward<A>(args)...))) {
      return state->environment->query(tag, std::forward<A>(args)...);
    }
  };

  static constexpr bool handles_exception =
      detail::count_signatures<
          set_error_t,
          detail::merge_signatures<error_types, detail::exception_signature>> ==
      detail::count_signatures<set_error_t, error_types>;

public:
  class promise_type : public detail::task_return<T, promise_type> {
  public:
    task get_return_object() noexcept {
      return task(std::coroutine_handle<promise_type>::from_promise(*this));
    }
    static constexpr std::suspend_always initial_suspend() noexcept {
      return {};
    }

    auto final_suspend() noexcept {
      struct awaiter {
        state_base *state;
        bool await_ready() const noexcept { return false; }
        void await_suspend(std::coroutine_handle<>) noexcept {
          state->finalize(*state);
        }
        void await_resume() const noexcept {}
      };

      return awaiter{state_};
    }

    void unhandled_exception() noexcept {
      if constexpr (handles_exception) {
        state_->exception = std::current_exception();
      } else {
        std::terminate();
      }
    }

    std::coroutine_handle<> unhandled_stopped() noexcept {
      state_->stop(*state_);
      return std::noop_coroutine();
    }

    template <class Error> auto yield_value(with_error<Error> error) {
      using Choice = detail::task_error_choice<Error &&, error_types>;

      struct awaiter {
        Error error;
        state_base *state;

        bool await_ready() const noexcept { return false; }
        void await_suspend(std::coroutine_handle<>) {
          using Payload = typename Choice::type;

          auto *active = state;
          if constexpr (std::is_reference_v<Payload> &&
                        !std::is_reference_v<Error>) {
            Error saved(std::move(error));
            Payload payload(std::move(saved));
            active->errors[Choice::selected](*active, std::addressof(payload));
          } else {
            Payload payload(std::forward<Error>(error));
            active->errors[Choice::selected](*active, std::addressof(payload));
          }
        }
        [[noreturn]] void await_resume() const noexcept { std::terminate(); }
      };

      return awaiter{std::forward<Error>(error.error), state_};
    }

    template <sender S> decltype(auto) await_transform(S &&sender) {
      if constexpr (std::same_as<start_scheduler_type, inline_scheduler>) {
        return as_awaitable(std::forward<S>(sender), *this);
      } else {
        return as_awaitable(affine(std::forward<S>(sender)), *this);
      }
    }

    promise_environment get_env() const noexcept { return {state_}; }

    static void *operator new(std::size_t size) {
      return detail::task_frame::allocate(size, allocator_type());
    }

    template <class Alloc, class... A>
    static void *operator new(std::size_t size, std::allocator_arg_t,
                              const Alloc &allocator, A &&...) {
      return detail::task_frame::allocate(size, allocator);
    }

    template <class This, class Alloc, class... A>
    static void *operator new(std::size_t size, const This &,
                              std::allocator_arg_t, const Alloc &allocator,
                              A &&...) {
      return detail::task_frame::allocate(size, allocator);
    }

    static void operator delete(void *pointer, std::size_t size) noexcept {
      detail::task_frame::deallocate(pointer, size);
    }

  private:
    friend struct detail::task_return<T, promise_type>;
    friend class task;
    state_base *state_ = nullptr;
  };

private:
  using Handle = std::coroutine_handle<promise_type>;

  template <class R> class operation : private state_base {
    using ReceiverEnvironment = env_of_t<R>;
    using Own = typename detail::task_own_environment<Environment, R>::type;

    static auto own_environment(const R &receiver) {
      if constexpr (std::constructible_from<Own, ReceiverEnvironment>) {
        return Own(execution26::get_env(receiver));
      } else {
        return Own();
      }
    }

    static auto task_environment(Own &own, const R &receiver) {
      if constexpr (std::constructible_from<Environment, Own &>) {
        return Environment(own);
      } else if constexpr (std::constructible_from<Environment,
                                                   ReceiverEnvironment>) {
        return Environment(execution26::get_env(receiver));
      } else {
        return Environment();
      }
    }

    static allocator_type task_allocator(const R &receiver) {
      if constexpr (requires {
                      allocator_type(
                          get_allocator(execution26::get_env(receiver)));
                    }) {
        return allocator_type(get_allocator(execution26::get_env(receiver)));
      } else {
        return allocator_type();
      }
    }

    template <class Error>
    static void deliver_error(state_base &base,
                              const volatile void *payload) noexcept {
      auto &self = static_cast<operation &>(base);

      using Datum = std::remove_reference_t<Error>;

      auto &error =
          *const_cast<Datum *>(static_cast<const volatile Datum *>(payload));
      self.destroy_frame();
      execution26::set_error(std::move(self.receiver_),
                             static_cast<Error &&>(error));
    }

    template <class... Errors>
    static consteval auto
    error_handlers(detail::types<set_error_t(Errors)...>) {
      return std::array<error_delivery, sizeof...(Errors)>{
          &deliver_error<Errors>...};
    }

    static constexpr auto errors_ = error_handlers(error_list{});

  public:
    using operation_state_concept = operation_state_tag;

    template <class Receiver>
    operation(Handle &handle, Receiver &&receiver)
        : receiver_(std::forward<Receiver>(receiver)),
          own_(own_environment(receiver_)),
          environment_(task_environment(own_, receiver_)),
          allocator_(task_allocator(receiver_)),
          stop_(get_stop_token(execution26::get_env(receiver_))),
          handle_(std::exchange(handle, {})) {
      this->environment = &environment_;
      this->allocator = &allocator_;
      this->stop_token = [](const state_base &base) noexcept {
        return static_cast<const operation &>(base).stop_.token();
      };
      this->errors = errors_.data();
      this->stop = [](state_base &base) noexcept {
        auto &self = static_cast<operation &>(base);
        self.destroy_frame();
        execution26::set_stopped(std::move(self.receiver_));
      };
      this->finalize = [](state_base &base) noexcept {
        auto &self = static_cast<operation &>(base);
        self.destroy_frame();
        if constexpr (handles_exception) {
          if (self.exception) {
            execution26::set_error(std::move(self.receiver_),
                                   std::move(self.exception));

            return;
          }
        }
        if constexpr (std::is_void_v<T>) {
          execution26::set_value(std::move(self.receiver_));
        } else {
          execution26::set_value(std::move(self.receiver_), self.result.take());
        }
      };
    }

    operation(operation &&) = delete;

    ~operation() {
      if (handle_) {
        destroy_frame();
      }
    }

    void start() & noexcept {
      if constexpr (requires {
                      start_scheduler_type(
                          get_start_scheduler(execution26::get_env(receiver_)));
                    }) {
        this->scheduler.emplace(
            get_start_scheduler(execution26::get_env(receiver_)));
      } else {
        this->scheduler.emplace();
      }

      handle_.promise().state_ = this;
      handle_.resume();
    }

  private:
    void destroy_frame() noexcept {
      stop_.detach();
      std::exchange(handle_, {}).destroy();
    }

    [[no_unique_address]] R receiver_;
    [[no_unique_address]] Own own_;
    [[no_unique_address]] Environment environment_;
    [[no_unique_address]] allocator_type allocator_;
    [[no_unique_address]] detail::task_stop_binding<
        stop_source_type, stop_token_of_t<ReceiverEnvironment>> stop_;
    Handle handle_;
  };

public:
  task(task &&other) noexcept : handle_(std::exchange(other.handle_, {})) {}
  ~task() {
    if (handle_) {
      handle_.destroy();
    }
  }

  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    return detail::merge_signatures<
        completion_signatures<detail::value_signature<T>>, error_types,
        completion_signatures<set_stopped_t()>>{};
  }

  template <receiver R> auto connect(R &&receiver) && {
    return operation<std::remove_cvref_t<R>>(handle_,
                                             std::forward<R>(receiver));
  }

private:
  explicit task(Handle handle) noexcept : handle_(handle) {}
  Handle handle_;
};

} // namespace sched_flow::execution26
