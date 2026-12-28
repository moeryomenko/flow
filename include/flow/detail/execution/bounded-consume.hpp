#pragma once

#include <flow/execution.hpp>
#include <flow/ext/handoff.hpp>

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <exception>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace flow::execution {

struct consumption_report {
  std::size_t received{};
  std::size_t started{};
  std::size_t completed{};
  std::size_t next_starts{};
  std::size_t peak_occupied{};
};

enum class consumption_phase { next, process, next_setup, process_setup };

template <class Error> struct consumption_error {
  consumption_phase phase;
  Error cause;
  std::optional<std::size_t> index;
};

namespace detail {

template <class T>
concept consumption_owner =
    std::same_as<T, std::decay_t<T>> &&
    ::flow::ext::handoff_detail::owns_payload<T> &&
    std::is_nothrow_move_constructible_v<T> && std::destructible<T>;

template <class E> struct consumption_env {
  inplace_stop_token token;
  native::detail::child_retirement &retirement;
  forwarded_environment<E> parent;

  auto query(get_stop_token_t) const noexcept { return token; }
  auto &query(retirement_query) const noexcept { return retirement; }

  template <forwarding_query_type Q, class... A>
    requires(!std::same_as<Q, get_stop_token_t> &&
             !std::same_as<Q, retirement_query>) &&
            has_query<forwarded_environment<E>, Q, A...>
  decltype(auto) query(const Q &q, A &&...args) const
      noexcept(noexcept(parent.query(q, std::forward<A>(args)...))) {
    return parent.query(q, std::forward<A>(args)...);
  }
};

template <class Sig> struct consumption_channel : std::false_type {};
template <> struct consumption_channel<set_stopped_t()> : std::true_type {};
template <class T>
struct consumption_channel<set_error_t(T)>
    : std::bool_constant<consumption_owner<std::remove_reference_t<T>> &&
                         !std::is_lvalue_reference_v<T>> {};

template <class... V, class... S>
consteval bool consumption_channels(completion_signatures<S...>) {
  return ((std::same_as<S, set_value_t(V...)> ||
           std::same_as<S, set_value_t(V && ...)>) ||
          ...) &&
         ((std::same_as<S, set_value_t(V...)> ||
           std::same_as<S, set_value_t(V && ...)> ||
           consumption_channel<S>::value) &&
          ...);
}

template <class... Errors> struct consumption_errors {
  using storage = variant_or_empty<consumption_error<Errors>...>;
  using signatures =
      unique_signatures<set_value_t(consumption_report), set_stopped_t(),
                        set_error_t(consumption_error<Errors>)...>;
};

enum class consumption_event { value, error, stopped, retired };

// The receiver types depend only on the discovered environment and signatures.
// Discovery can therefore check the very same connect calls used by the pump.
template <class Item, class E, class Errors> struct consumption_entry {
  void *owner{};
  consumption_env<E> (*environment)(consumption_entry &) noexcept {};
  void (*publish)(consumption_entry &, consumption_event) noexcept {};
  std::optional<Item> item;
  std::optional<std::size_t> index;
  std::optional<typename Errors::storage> failure;

  template <class T> void fail(consumption_phase phase, T &&error) noexcept {
    using Failure = consumption_error<std::decay_t<T>>;

    // Direct-initialize the cause even for an explicit move constructor.
    failure.emplace(
        std::in_place_type<Failure>,
        Failure{phase, std::decay_t<T>(std::forward<T>(error)), index});
    publish(*this, consumption_event::error);
  }
};

template <class Item, class E, class Errors, bool Pull>
struct consumption_receiver {
  using receiver_concept = receiver_tag;
  consumption_entry<Item, E, Errors> *entry;
  consumption_env<E> get_env() const noexcept {
    return entry->environment(*entry);
  }

  void set_value(std::optional<Item> &&value) && noexcept
    requires Pull
  {
    if (value)
      entry->item.emplace(std::move(*value));

    entry->publish(*entry, consumption_event::value);
  }
  void set_value() && noexcept
    requires(!Pull)
  {
    entry->publish(*entry, consumption_event::value);
  }
  template <class T> void set_error(T &&error) && noexcept {
    entry->fail(Pull ? consumption_phase::next : consumption_phase::process,
                std::forward<T>(error));
  }
  void set_stopped() && noexcept {
    entry->publish(*entry, consumption_event::stopped);
  }
};

struct consumption_cancel {
  void *owner;
  void (*stop)(void *) noexcept;
  void operator()() const noexcept { stop(owner); }
};

template <class E>
using consumption_registration =
    stop_callback_for_t<stop_token_of_t<E>, consumption_cancel>;

template <class Item, class N, class P, class E> struct consumption_traits {
  using Source = std::invoke_result_t<N &>;
  using Processor = std::invoke_result_t<P &, Item &, std::size_t>;
  using Input = completion_signatures_of_t<Source, consumption_env<E>>;
  using Output = completion_signatures_of_t<Processor, consumption_env<E>>;
  using Errors = rebind_t<
      consumption_errors,
      typename concatenate<types<std::exception_ptr>,
                           gather_t<set_error_t, std::decay_t, Input>,
                           gather_t<set_error_t, std::decay_t, Output>>::type>;
  using Read = consumption_receiver<Item, E, Errors, true>;
  using Work = consumption_receiver<Item, E, Errors, false>;
};

template <class Item, class N, class P, class E>
consteval auto consumption_signatures() {
  using Env = consumption_env<E>;
  if constexpr (sender_in<std::invoke_result_t<N &>, Env> &&
                sender_in<std::invoke_result_t<P &, Item &, std::size_t>,
                          Env> &&
                requires { typename consumption_registration<E>; }) {
    using T = consumption_traits<Item, N, P, E>;
    if constexpr (consumption_channels<std::optional<Item>>(
                      typename T::Input{}) &&
                  consumption_channels<>(typename T::Output{}) &&
                  std::is_nothrow_constructible_v<consumption_registration<E>,
                                                  const stop_token_of_t<E> &,
                                                  consumption_cancel> &&
                  std::destructible<consumption_registration<E>>) {
      if constexpr (sender_to<typename T::Source, typename T::Read> &&
                    sender_to<typename T::Processor, typename T::Work>)
        return typename T::Errors::signatures{};
      else
        return unavailable_signatures{};
    } else
      return unavailable_signatures{};
  } else
    return unavailable_signatures{};
}

constexpr bool consumption_fits(std::size_t count, std::size_t size) noexcept {
  return count && count <= 65536 &&
         size <= std::numeric_limits<std::size_t>::max() / count;
}

// One successful pull produces at most one start and one completion. Guarding
// the larger pull count (including EOF) also bounds every index and subtotal.
constexpr bool consumption_can_pull(const consumption_report &report) noexcept {
  return report.next_starts != std::numeric_limits<std::size_t>::max();
}

template <class Item, class N, class P, class R, class Alloc>
class consumption_control final
    : public native::detail::child_control_lifetime<
          consumption_control<Item, N, P, R, Alloc>, false> {
  using E = env_of_t<R>;
  using T = consumption_traits<Item, N, P, E>;
  using Entry = consumption_entry<Item, E, typename T::Errors>;
  using Event = consumption_event;
  struct slot : Entry {
    slot *link{};
    Event event{};
    bool first_error{};
    std::optional<native::detail::child_retirement> retirement;
    std::optional<connect_result_t<typename T::Source, typename T::Read>> read;
    std::optional<connect_result_t<typename T::Processor, typename T::Work>>
        work;
  };
  using Storage =
      typename std::allocator_traits<Alloc>::template rebind_alloc<slot>;

  R receiver_;
  N next_;
  P process_;
  inplace_stop_source stop_;
  std::optional<consumption_registration<E>> registration_;
  std::vector<slot, Storage> slots_;
  std::mutex mutex_;
  slot *free_{};
  slot *ready_{};
  slot *tail_{};
  std::size_t occupied_{};
  bool driving_{};
  bool started_{};
  bool stopping_{};
  bool failed_{};
  bool done_{};

  // Only the elected driver touches the following fields.
  bool cancelling_{};
  bool reading_{};
  bool eof_{};
  consumption_report report_;
  std::optional<typename T::Errors::storage> failure_;

  static consumption_control &owner(Entry &entry) noexcept {
    return *static_cast<consumption_control *>(entry.owner);
  }

  // A slot publishes once for completion and once for actual retirement.
  // Never run a destructor, callback, factory or receiver under the mutex.
  void notify(slot *s, Event event) noexcept {
    auto keep = this->pin();
    {
      std::lock_guard lock(mutex_);
      if (done_)
        return;
      if (event == Event::error || event == Event::stopped)
        stopping_ = true;
      if (s) {
        s->event = event;
        if (event == Event::error)
          s->first_error = !std::exchange(failed_, true);

        s->link = nullptr;
        if (tail_)
          tail_->link = s;
        else
          ready_ = s;

        tail_ = s;
      }
      if (std::exchange(driving_, true))
        return;
    }

    pump();
  }

  template <bool Pull> void launch(slot &s) noexcept {
    s.retirement.emplace(&s, [](void *p) noexcept {
      auto &entry = *static_cast<slot *>(p);
      owner(entry).notify(&entry, Event::retired);
    });
    try {
      if constexpr (Pull) {
        if (!consumption_can_pull(report_))
          throw std::overflow_error("bounded_consume pull count");

        s.read.emplace(emplace_operation{[&] {
          return execution::connect(std::invoke(next_), typename T::Read{&s});
        }});
      } else {
        s.work.emplace(emplace_operation{[&] {
          return execution::connect(
              std::invoke(process_, *s.item, std::size_t(*s.index)),
              typename T::Work{&s});
        }});
      }
    } catch (...) {
      s.fail(Pull ? consumption_phase::next_setup
                  : consumption_phase::process_setup,
             std::current_exception());
      return;
    }

    bool skip;
    {
      std::lock_guard lock(mutex_);
      skip = stopping_;
    }

    if (skip)
      notify(&s, Event::stopped);
    else if constexpr (Pull) {
      ++report_.next_starts;
      execution::start(*s.read);
    } else {
      ++report_.started;
      execution::start(*s.work);
    }
  }

  void retire(slot &s) noexcept {
    if (s.event == Event::error) {
      if (s.first_error)
        failure_.emplace(std::move(*s.failure));
      s.failure.reset();
    }
    if (s.event == Event::value) {
      if (s.index)
        ++report_.completed;
      else if (!s.item)
        eof_ = true;
    }
    s.read.reset();
    s.work.reset();
    // An inline notification only queues work, even during start or cancel.
    // Retained children drop their holds after destroying their members.
    s.retirement->release();
  }

  void drained(slot &s) noexcept {
    if (!s.index) {
      reading_ = false;
      if (s.item) {
        s.index = report_.received++;

        bool run;
        {
          std::lock_guard lock(mutex_);
          run = !stopping_;
        }

        if (run) {
          launch<false>(s);
          return;
        }
      }
    }
    s.item.reset();
    s.index.reset();
    s.link = free_;
    free_ = &s;
    --occupied_;
  }

  void pump() noexcept {
    for (;;) {
      slot *s = nullptr;

      bool pull = false;

      bool cancel = false;
      {
        std::lock_guard lock(mutex_);
        if (stopping_ && !cancelling_) {
          cancelling_ = cancel = true;
        } else if (ready_) {
          s = ready_;

          ready_ = s->link;
          if (!ready_)
            tail_ = nullptr;
        } else if (!stopping_ && !eof_ && !reading_ && free_) {
          s = free_;
          free_ = s->link;
          reading_ = pull = true;
          report_.peak_occupied = std::max(report_.peak_occupied, ++occupied_);
        } else if ((stopping_ || eof_) && !occupied_) {
          done_ = true;
        } else {
          driving_ = false;
          return;
        }
      }

      if (cancel)
        stop_.request_stop();
      else if (pull)
        launch<true>(*s);
      else if (s) {
        if (s->event == Event::retired)
          drained(*s);
        else
          retire(*s);
      } else {
        registration_.reset();
        if (failure_)
          std::visit(
              [this](auto &e) noexcept {
                execution::set_error(std::move(receiver_), std::move(e));
              },
              *failure_);
        else if (stopping_)
          execution::set_stopped(std::move(receiver_));
        else
          execution::set_value(std::move(receiver_), std::move(report_));

        return;
      }
    }
  }

public:
  static void check(std::size_t count) {
    if (!consumption_fits(count, sizeof(slot)))
      throw std::length_error("bounded_consume storage");
  }

  template <class Receiver>
  consumption_control(Receiver &&receiver, N &&next, P &&process,
                      std::size_t count, const Alloc &allocator)
      : receiver_(std::forward<Receiver>(receiver)), next_(std::move(next)),
        process_(std::move(process)), slots_(count, Storage(allocator)) {
    this->register_retirement(native_poll_environment<R>{&receiver_});
    for (auto &s : slots_) {
      s.owner = this;
      s.environment = [](Entry &e) noexcept -> consumption_env<E> {
        auto &self = owner(e);

        return {self.stop_.get_token(),
                *static_cast<slot &>(e).retirement,
                {execution::get_env(self.receiver_)}};
      };
      s.publish = [](Entry &e, Event event) noexcept {
        owner(e).notify(&static_cast<slot &>(e), event);
      };
      s.link = free_;
      free_ = &s;
    }
  }

  void start() noexcept {
    {
      std::lock_guard lock(mutex_);
      if (std::exchange(started_, true))
        std::terminate();

      driving_ = true;
    }

    const auto token = get_stop_token(execution::get_env(receiver_));
    registration_.emplace(
        token,
        consumption_cancel{this, [](void *p) noexcept {
                             static_cast<consumption_control *>(p)->notify(
                                 nullptr, Event::stopped);
                           }});
    pump();
  }
};

template <class Control> struct consumption_operation {
  using operation_state_concept = operation_state_tag;
  std::shared_ptr<Control> control;
  void start() & noexcept {
    auto keep = control;
    keep->start();
  }
};

template <class Item, class N, class P> struct consumption_sender {
  using sender_concept = sender_tag;
  N next;
  P process;
  std::size_t count;

  template <class Self, class E>
  static consteval auto get_completion_signatures() {
    if constexpr (std::same_as<Self, consumption_sender> ||
                  std::same_as<Self, consumption_sender &&>)
      return consumption_signatures<Item, N, P, E>();
    else
      return unavailable_signatures{};
  }

  template <receiver R>
    requires std::constructible_from<std::decay_t<R>, R> &&
             sender_in<consumption_sender, env_of_t<R>> &&
             receiver_of<
                 R, completion_signatures_of_t<consumption_sender, env_of_t<R>>>
  auto connect(R &&receiver) && {
    auto allocator = [&] {
      if constexpr (std::invocable<get_allocator_t, env_of_t<R>>)
        return execution::get_allocator(execution::get_env(receiver));
      else
        return std::allocator<std::byte>{};
    }();

    using Control =
        consumption_control<Item, N, P, std::decay_t<R>, decltype(allocator)>;

    Control::check(count);

    return consumption_operation<Control>{std::allocate_shared<Control>(
        allocator, std::forward<R>(receiver), std::move(next),
        std::move(process), count, allocator)};
  }
};

} // namespace detail

template <detail::consumption_owner Item, class Next, class Process>
  requires std::move_constructible<Next> && std::move_constructible<Process> &&
           std::invocable<Next &> &&
           std::invocable<Process &, Item &, std::size_t> &&
           sender<std::invoke_result_t<Next &>> &&
           sender<std::invoke_result_t<Process &, Item &, std::size_t>>
auto bounded_consume(Next next, Process process, std::size_t max_inflight) {
  if (!detail::consumption_fits(max_inflight, 1))
    throw std::invalid_argument("bounded_consume limit must be in [1, 65536]");

  return detail::consumption_sender<Item, Next, Process>{
      std::move(next), std::move(process), max_inflight};
}

} // namespace flow::execution
