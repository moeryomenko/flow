#pragma once

#include <flow/detail/execution/protocol.hpp>

#include <concepts>
#include <cstddef>
#include <exception>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace flow::execution {
namespace detail {
template <class R> class acquire_operation;
struct cancel_acquire;
} // namespace detail

// Borrowed lifetime: the semaphore outlives every operation and permit.
// No heap allocation, worker, scheduler hop or user callback under its mutex.
class async_semaphore {
public:
  class permit {
    friend class async_semaphore;
    async_semaphore *owner_ = nullptr;
    explicit permit(async_semaphore *p) noexcept : owner_(p) {}

  public:
    permit() noexcept = default;
    permit(const permit &) = delete;
    permit &operator=(const permit &) = delete;
    permit(permit &&x) noexcept : owner_(std::exchange(x.owner_, nullptr)) {}
    permit &operator=(permit &&x) noexcept {
      if (this != &x) {
        // Install the new ownership before release can reenter user code.
        auto *old = std::exchange(owner_, std::exchange(x.owner_, nullptr));
        if (old)
          old->give_back();
      }

      return *this;
    }
    ~permit() { reset(); }
    explicit operator bool() const noexcept { return owner_ != nullptr; }
    void reset() noexcept {
      auto *old = std::exchange(owner_, nullptr);
      if (old)
        old->give_back();
    }
  };

private:
  template <class R> friend class detail::acquire_operation;
  friend struct detail::cancel_acquire;
  enum class outcome { acquired, stopped };
  struct waiter {
    friend class async_semaphore;
    using callback = void (*)(waiter *, outcome, permit) noexcept;
    explicit waiter(callback fn) noexcept : complete(fn) {}
    waiter(const waiter &) = delete;
    waiter &operator=(const waiter &) = delete;
    ~waiter() {
      if (state == phase::queued || pending)
        std::terminate();
    }

  private:
    enum class phase { initial, queued, terminal };
    waiter *previous = nullptr;
    waiter *next = nullptr;
    callback complete;
    phase state = phase::initial;
    bool cancelled = false;
    bool pending = false;
    async_semaphore *grant = nullptr;
  };

public:
  explicit async_semaphore(std::size_t capacity)
      : available_(capacity), capacity_(capacity) {
    if (!capacity)
      throw std::invalid_argument("semaphore capacity is zero");
  }
  async_semaphore(const async_semaphore &) = delete;
  async_semaphore &operator=(const async_semaphore &) = delete;
  ~async_semaphore() {
    // Not an implicit close/join. External callers must already be quiescent.
    if (head_ || available_ != capacity_)
      std::terminate();
  }

  [[nodiscard]] std::optional<permit> try_acquire() noexcept {
    std::lock_guard lock(mutex_);

    if (closed_ || head_ || !available_)
      return std::nullopt;

    --available_;

    return permit(this);
  }

private:
  void start(waiter &w) noexcept {
    outcome result;
    {
      std::lock_guard lock(mutex_);

      if (w.state != waiter::phase::initial)
        std::terminate();

      if (closed_ || w.cancelled) {
        result = outcome::stopped;
      } else if (available_ && !head_) {
        --available_;
        result = outcome::acquired;
      } else {
        w.state = waiter::phase::queued;

        w.previous = tail_;
        if (tail_)
          tail_->next = &w;
        else
          head_ = &w;

        tail_ = &w;

        return;
      }

      w.state = waiter::phase::terminal;
    }
    // Terminal delivery may destroy w. Do not touch it afterwards.
    w.complete(&w, result,
               result == outcome::acquired ? permit(this) : permit{});
  }

  void cancel(waiter &w) noexcept {
    {
      std::lock_guard lock(mutex_);

      if (w.state == waiter::phase::initial) {
        w.cancelled = true;
        return;
      }

      if (w.state == waiter::phase::terminal)
        return;

      unlink(w);
    }

    w.complete(&w, outcome::stopped, permit{});
  }

public:
  void close() noexcept {
    // Detach one at a time: an unlocked intrusive list would let concurrent
    // cancellation destroy a not-yet-visited node. Other close calls may help.
    for (;;) {
      waiter *selected;
      {
        std::lock_guard lock(mutex_);

        closed_ = true;

        selected = head_;
        if (!selected)
          return;

        unlink(*selected);
      }

      dispatch(*selected, nullptr);
    }
  }

private:
  void unlink(waiter &w) noexcept {
    if (w.previous)
      w.previous->next = w.next;
    else
      head_ = w.next;

    if (w.next)
      w.next->previous = w.previous;
    else
      tail_ = w.previous;

    w.previous = w.next = nullptr;
    w.state = waiter::phase::terminal;
  }
  void give_back() noexcept {
    waiter *selected;
    {
      std::lock_guard lock(mutex_);
      // close linearizes before draining callbacks. A reentrant release from
      // a stopped callback must not grant another still-linked waiter.
      selected = closed_ ? nullptr : head_;
      if (!selected) {
        ++available_;
        return;
      }

      unlink(*selected);
      // Ownership transfers directly; available_ stays unchanged.
    }

    dispatch(*selected, this);
  }

  // A detached waiter remains owned by its operation until terminal entry.
  // Reuse its link on this thread only. Cancellation observes terminal under
  // the mutex and never touches the detached link. Pop before invoking the
  // receiver, which may destroy this operation or append further waiters.
  static void dispatch(waiter &selected, async_semaphore *grant) noexcept {
    struct drain {
      waiter *head;
      waiter *tail;
      bool active;
    };

    static thread_local constinit drain ready{};

    selected.pending = true;
    selected.grant = grant;

    if (ready.tail)
      ready.tail->next = &selected;
    else
      ready.head = &selected;

    ready.tail = &selected;

    if (ready.active)
      return;

    ready.active = true;

    while (auto *current = ready.head) {
      ready.head = current->next;
      if (!ready.head)
        ready.tail = nullptr;

      current->next = nullptr;
      current->pending = false;
      auto *owner = current->grant;
      current->complete(current, owner ? outcome::acquired : outcome::stopped,
                        permit(owner));
    }

    ready.active = false;
  }
  std::mutex mutex_;
  waiter *head_ = nullptr;
  waiter *tail_ = nullptr;
  std::size_t available_;
  const std::size_t capacity_;
  bool closed_ = false;
};

namespace detail {

struct cancel_acquire {
  async_semaphore *semaphore;
  async_semaphore::waiter *request;

  void operator()() const noexcept { semaphore->cancel(*request); }
};

template <class R> using acquire_token = stop_token_of_t<env_of_t<R>>;

template <class R>
using acquire_callback = stop_callback_for_t<acquire_token<R>, cancel_acquire>;

template <class R>
concept acquire_registration =
    requires { typename acquire_callback<R>; } &&
    std::is_nothrow_constructible_v<acquire_callback<R>,
                                    const acquire_token<R> &, cancel_acquire> &&
    std::destructible<acquire_callback<R>>;

// Specializations for test receivers can pause at unlocked boundaries.
// Production instantiations have no hooks, storage or runtime branches.
template <class R> struct acquire_hooks {};

template <class R> class acquire_operation : private async_semaphore::waiter {
  async_semaphore *semaphore_;
  R receiver_;
  std::optional<acquire_callback<R>> callback_;

  static void deliver(waiter *base, async_semaphore::outcome result,
                      async_semaphore::permit permit) noexcept {
    auto *self = static_cast<acquire_operation *>(base);
    if constexpr (requires { acquire_hooks<R>::detached(self->receiver_); }) {
      acquire_hooks<R>::detached(self->receiver_);
    }

    // Retire concurrent cancellation before terminal entry can delete us.
    self->callback_.reset();
    if (result == async_semaphore::outcome::acquired) {
      execution::set_value(std::move(self->receiver_), std::move(permit));
    } else {
      execution::set_stopped(std::move(self->receiver_));
    }
  }

public:
  using operation_state_concept = operation_state_tag;

  template <class Receiver>
  acquire_operation(async_semaphore &semaphore, Receiver &&receiver) noexcept(
      std::is_nothrow_constructible_v<R, Receiver>)
      : waiter(&deliver), semaphore_(&semaphore),
        receiver_(std::forward<Receiver>(receiver)) {}

  acquire_operation(acquire_operation &&) = delete;

  void start() & noexcept {
    const auto token = get_stop_token(execution::get_env(receiver_));
    // A synchronous callback records intent until emplace has returned.
    callback_.emplace(token, cancel_acquire{semaphore_, this});
    if constexpr (requires { acquire_hooks<R>::registered(receiver_); }) {
      acquire_hooks<R>::registered(receiver_);
    }

    semaphore_->start(*this);
  }
};

struct acquire_sender {
  using sender_concept = sender_tag;
  using signatures = completion_signatures<set_value_t(async_semaphore::permit),
                                           set_stopped_t()>;
  async_semaphore *semaphore;

  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    return signatures{};
  }

  template <class R>
    requires receiver_of<R, signatures> &&
             std::constructible_from<std::decay_t<R>, R> &&
             acquire_registration<std::decay_t<R>>
  auto connect(R &&receiver) const
      noexcept(std::is_nothrow_constructible_v<std::decay_t<R>, R>)
          -> acquire_operation<std::decay_t<R>> {
    return {*semaphore, std::forward<R>(receiver)};
  }
};

} // namespace detail

[[nodiscard]] inline auto async_acquire(async_semaphore &semaphore) noexcept {
  return detail::acquire_sender{&semaphore};
}

} // namespace flow::execution
