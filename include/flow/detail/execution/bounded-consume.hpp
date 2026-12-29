#pragma once

#include <flow/detail/execution/consumption-window.hpp>
#include <flow/detail/execution/semaphore.hpp>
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

enum class consumption_phase {
  next,
  process,
  next_setup,
  process_setup,
  commit,
  commit_setup
};

template <class Factory> struct async_commit_policy {
  Factory factory;
};
template <std::move_constructible Factory> auto async_commit(Factory factory) {
  return async_commit_policy<Factory>{std::move(factory)};
}

template <class Error> struct consumption_error {
  consumption_phase phase;
  Error cause;
  std::optional<std::size_t> index;
};

namespace detail {

// Scheduling can succeed after cancellation. Check the forwarded token
// again at the actual admission point, before touching the borrowed factory.
struct admission_gate {
  using sender_concept = sender_tag;
  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    return completion_signatures<set_value_t(), set_stopped_t()>{};
  }
  template <class R> struct operation {
    using operation_state_concept = operation_state_tag;
    R receiver;
    void start() & noexcept {
      if (execution::get_stop_token(execution::get_env(receiver))
              .stop_requested())
        execution::set_stopped(std::move(receiver));
      else
        execution::set_value(std::move(receiver));
    }
  };
  template <class R> auto connect(R r) const {
    return operation<R>{std::move(r)};
  }
};

template <class Next> auto admitted_pull(Next &next) {
  return execution::let_value(
      admission_gate{},
      [source = std::addressof(next)] { return std::invoke(*source); });
}

template <class Next> struct shared_admission {
  async_semaphore *quota;
  Next next;
  bool private_window{};
};

struct no_quota {};
template <class N> struct pull_access {
  using grant = no_quota;
  static decltype(auto) make(N &next, grant &)
    requires std::invocable<N &>
  {
    return std::invoke(next);
  }
};

template <class N>
auto start_admitted(N &next, typename pull_access<N>::grant &grant) {
  return execution::let_value(admission_gate{}, [&next, &grant] {
    return pull_access<N>::make(next, grant);
  });
}

template <class N> struct pull_access<shared_admission<N>> {
  struct grant {
    async_semaphore::permit outer;
    [[no_unique_address]] typename pull_access<N>::grant inner;
    void reset() noexcept {
      if constexpr (!std::same_as<typename pull_access<N>::grant, no_quota>)
        inner.reset();

      outer.reset();
    }
  };
  static auto make(shared_admission<N> &source, grant &slot) {
    return execution::let_value(
        execution::async_acquire(*source.quota),
        [&source, &slot](async_semaphore::permit &permit) {
          slot.outer = std::move(permit);
          return start_admitted(source.next, slot.inner);
        });
  }
};
template <class N>
using pull_sender = decltype(pull_access<N>::make(
    std::declval<N &>(), std::declval<typename pull_access<N>::grant &>()));

struct fixed_reservation {};
struct unordered_delivery {};

template <class Process, class Measure, class Commit> struct window_process {
  Process process;
  [[no_unique_address]] Measure measure;
  [[no_unique_address]] Commit commit;

  template <class Item>
  decltype(auto) operator()(Item &item, std::size_t index) {
    return std::invoke(process, item, std::size_t(index));
  }
};
template <class C> inline constexpr bool is_async_commit = false;
template <class F>
inline constexpr bool is_async_commit<async_commit_policy<F>> = true;

template <class C, class Item>
concept async_commit_for = is_async_commit<C> && requires(C &c, Item &x) {
  { std::invoke(c.factory, x, std::size_t{}) } -> sender;
};
template <class P, class Item> struct publication {
  static constexpr bool enabled = false;
  using source = decltype(execution::just());
};
template <class P, class M, class F, class Item>
struct publication<window_process<P, M, async_commit_policy<F>>, Item> {
  static constexpr bool enabled = true;
  using source = std::invoke_result_t<F &, Item &, std::size_t>;
};

template <class P> inline constexpr bool has_window = false;
template <class P, class M, class C>
inline constexpr bool has_window<window_process<P, M, C>> = true;

template <class P> inline constexpr bool ordered_window = false;
template <class P, class M, class C>
inline constexpr bool ordered_window<window_process<P, M, C>> =
    !std::same_as<C, unordered_delivery>;

template <class P> inline constexpr bool measured_window = false;
template <class P, class M, class C>
inline constexpr bool measured_window<window_process<P, M, C>> =
    !std::same_as<M, fixed_reservation>;

template <class T>
concept consumption_owner =
    std::same_as<T, std::decay_t<T>> &&
    ::flow::ext::handoff_detail::owns_payload<T> &&
    std::is_nothrow_move_constructible_v<T> && std::destructible<T>;

// A processing sender can itself start another bounded operation. Carry
// the last public quota through forwarding environments, including an
// ACK from a dynamically selected child. A private window has no public
// address rank. No permit is acquired while inspecting the environment.
struct permit_query : forwarding_query_t {};
template <class E> async_semaphore *held_permit(const E &e) noexcept {
  if constexpr (requires {
                  {
                    e.query(permit_query{})
                  } noexcept -> std::same_as<async_semaphore *>;
                })
    return e.query(permit_query{});
  else
    return nullptr;
}
template <class N> struct first_quota;
template <class N> async_semaphore *last_permit(const N &n) noexcept {
  if constexpr (requires { n.next; } &&
                !std::same_as<typename pull_access<N>::grant, no_quota>) {
    if (auto *inner = last_permit(n.next))
      return inner;
  }

  return first_quota<N>::get(n);
}
struct consumption_cancel {
  void *owner;
  void (*stop)(void *) noexcept;
  void operator()() const noexcept { stop(owner); }
};

struct cancel_merge_query : forwarding_query_t {};

template <class E> struct consumption_env {
  inplace_stop_token token;
  native::detail::child_retirement &retirement;
  forwarded_environment<E> parent;
  async_semaphore *held{};
  consumption_cancel cancel{};
  auto query(cancel_merge_query) const noexcept { return cancel; }

  async_semaphore *query(permit_query) const noexcept {
    return held ? held : held_permit(parent);
  }

  auto query(get_stop_token_t) const noexcept { return token; }
  auto &query(retirement_query) const noexcept { return retirement; }

  template <forwarding_query_type Q, class... A>
    requires(!std::same_as<Q, get_stop_token_t> &&
             !std::same_as<Q, retirement_query> &&
             !std::same_as<Q, permit_query> &&
             !std::same_as<Q, cancel_merge_query>) &&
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

// An ACK or a commit may be known to always fail or stop. Only a
// successful alternative (if present) must carry no values.
template <class... S>
consteval bool void_child_channels(completion_signatures<S...>) {
  return sizeof...(S) != 0 &&
         ((std::same_as<S, set_value_t()> || consumption_channel<S>::value) &&
          ...);
}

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

template <class Item, class E, class Errors, bool Pull, bool Commit = false>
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
    entry->fail(Pull     ? consumption_phase::next
                : Commit ? consumption_phase::commit
                         : consumption_phase::process,
                std::forward<T>(error));
  }
  void set_stopped() && noexcept {
    entry->publish(*entry, consumption_event::stopped);
  }
};

template <class E>
using consumption_registration =
    stop_callback_for_t<stop_token_of_t<E>, consumption_cancel>;

template <class Item, class N, class P, class E> struct consumption_traits {
  using Source = pull_sender<N>;
  using Processor = std::invoke_result_t<P &, Item &, std::size_t>;
  using Publisher = typename publication<P, Item>::source;
  using Published = completion_signatures_of_t<Publisher, consumption_env<E>>;
  using Input = completion_signatures_of_t<Source, consumption_env<E>>;
  using Output = completion_signatures_of_t<Processor, consumption_env<E>>;
  using Errors = rebind_t<
      consumption_errors,
      typename concatenate<
          types<std::exception_ptr>, gather_t<set_error_t, std::decay_t, Input>,
          gather_t<set_error_t, std::decay_t, Output>,
          gather_t<set_error_t, std::decay_t, Published>>::type>;
  using Read = consumption_receiver<Item, E, Errors, true>;
  using Work = consumption_receiver<Item, E, Errors, false>;
  using Commit = consumption_receiver<Item, E, Errors, false, true>;
};

template <class Item, class N, class P, class E>
consteval auto consumption_signatures() {
  using Env = consumption_env<E>;
  if constexpr (sender_in<pull_sender<N>, Env> &&
                sender_in<typename publication<P, Item>::source, Env> &&
                sender_in<std::invoke_result_t<P &, Item &, std::size_t>,
                          Env> &&
                requires { typename consumption_registration<E>; }) {
    using T = consumption_traits<Item, N, P, E>;
    if constexpr (consumption_channels<std::optional<Item>>(
                      typename T::Input{}) &&
                  void_child_channels(typename T::Output{}) &&
                  void_child_channels(typename T::Published{}) &&
                  std::is_nothrow_constructible_v<consumption_registration<E>,
                                                  const stop_token_of_t<E> &,
                                                  consumption_cancel> &&
                  std::destructible<consumption_registration<E>>) {
      if constexpr (sender_to<typename T::Source, typename T::Read> &&
                    sender_to<typename T::Processor, typename T::Work> &&
                    sender_to<typename T::Publisher, typename T::Commit>)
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
  struct no_charge {};
  struct no_order {};
  struct no_budget {
    explicit no_budget(consumption_limits) {}
  };
  static constexpr bool asynchronous = publication<P, Item>::enabled;
  struct no_publication {};
  struct slot : Entry {
    slot *link{};
    Event event{};
    bool first_error{};
    [[no_unique_address]] typename pull_access<N>::grant permit;
    [[no_unique_address]] std::conditional_t<has_window<P>, std::size_t,
                                             no_charge> charge{};
    [[no_unique_address]] std::conditional_t<ordered_window<P>, slot *,
                                             no_order> pending{};
    std::optional<native::detail::child_retirement> retirement;
    std::optional<connect_result_t<typename T::Source, typename T::Read>> read;
    std::optional<connect_result_t<typename T::Processor, typename T::Work>>
        work;
    [[no_unique_address]] std::conditional_t<
        asynchronous,
        std::optional<
            connect_result_t<typename T::Publisher, typename T::Commit>>,
        no_publication> publish_op;
  };
  using Storage =
      typename std::allocator_traits<Alloc>::template rebind_alloc<slot>;

  R receiver_;
  N next_;
  async_semaphore *held_{};
  P process_;
  inplace_stop_source stop_;
  std::optional<consumption_registration<E>> registration_;
  using Slots =
      std::conditional_t<has_window<P>, consumption_slots<slot, Storage>,
                         std::vector<slot, Storage>>;
  Slots slots_;
  [[no_unique_address]] std::conditional_t<has_window<P>, consumption_budget,
                                           no_budget> budget_;
  [[no_unique_address]] std::conditional_t<
      ordered_window<P>, consumption_order<slot>, no_order> pending_;

  static Slots make_slots(consumption_limits limits, const Storage &allocator) {
    if constexpr (has_window<P>)
      return Slots(limits, allocator);
    else
      return Slots(limits.max_inflight, allocator);
  }

  bool available() const noexcept {
    if constexpr (has_window<P>)
      return budget_.available(occupied_, ordered_window<P>);

    return true;
  }

  // Only the elected driver reads this pointer. No second commit can
  // be selected until the first has retired, even after inline completion.
  slot *publishing_{};
  slot *take_commit() noexcept {
    if (publishing_)
      return nullptr;
    if constexpr (ordered_window<P>)
      return pending_.take(slots_);

    return nullptr;
  }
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
          return execution::connect(pull_access<N>::make(next_, s.permit),
                                    typename T::Read{&s});
        }});
      } else {
        if constexpr (measured_window<P>)
          budget_.shrink(s.charge,
                         std::invoke(process_.measure, std::as_const(*s.item)));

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

  void launch_publication(slot &s) noexcept
    requires(asynchronous)
  {
    publishing_ = &s;
    s.retirement.emplace(&s, [](void *p) noexcept {
      auto &entry = *static_cast<slot *>(p);
      owner(entry).notify(&entry, Event::retired);
    });
    try {
      s.publish_op.emplace(emplace_operation{[&] {
        return execution::connect(std::invoke(process_.commit.factory, *s.item,
                                              std::size_t(*s.index)),
                                  typename T::Commit{&s});
      }});
    } catch (...) {
      s.fail(consumption_phase::commit_setup, std::current_exception());
      return;
    }

    bool skip;
    {
      std::lock_guard lock(mutex_);
      skip = stopping_;
    }

    if (skip)
      notify(&s, Event::stopped);
    else
      execution::start(*s.publish_op);
  }

  void retire(slot &s) noexcept {
    if (s.event == Event::error) {
      if (s.first_error)
        failure_.emplace(std::move(*s.failure));
      s.failure.reset();
    }
    if (s.event == Event::value && publishing_ != &s) {
      if (s.index)
        ++report_.completed;
      else if (!s.item)
        eof_ = true;
    }
    s.read.reset();
    s.work.reset();
    if constexpr (asynchronous)
      s.publish_op.reset();
    // An inline notification only queues work, even during start or cancel.
    // Retained children drop their holds after destroying their members.
    s.retirement->release();
  }

  void drained(slot &s) noexcept {
    if (publishing_ == &s) {
      publishing_ = nullptr;
      recycle(s);

      return;
    }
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
    } else if constexpr (ordered_window<P>) {
      if (!cancelling_) {
        pending_.insert(slots_, s);
        return;
      }
    }

    recycle(s);
  }

  void recycle(slot &s) noexcept {
    s.item.reset();
    if constexpr (has_window<P>)
      budget_.release(s.charge);
    if constexpr (!std::same_as<typename pull_access<N>::grant, no_quota>)
      s.permit.reset();
    s.index.reset();
    s.link = free_;
    free_ = &s;
    --occupied_;
  }

  consumption_cancel cancellation() noexcept {
    return {this, [](void *p) noexcept {
              static_cast<consumption_control *>(p)->notify(nullptr,
                                                            Event::stopped);
            }};
  }

  // A failed child can retain payloads past its terminal. Stop its siblings
  // now, before recycling a slot can wake the next queued pull. The outer
  // driver still waits for the child's indexed error and retirement.
  template <class Source> void cancel_merge(const Source &) noexcept {}
  template <class Next>
  void cancel_merge(const shared_admission<Next> &source) noexcept {
    if (!source.private_window)
      return;

    source.quota->close();
    if constexpr (requires {
                    {
                      execution::get_env(receiver_).query(cancel_merge_query{})
                    } noexcept -> std::same_as<consumption_cancel>;
                  }) {
      auto cancel = execution::get_env(receiver_).query(cancel_merge_query{});
      if (cancel.stop)
        cancel();
    }
  }

  void pump() noexcept {
    for (;;) {
      slot *s = nullptr;

      bool pull = false;

      bool cancel = false;

      bool commit = false;
      {
        std::lock_guard lock(mutex_);
        if (stopping_ && !cancelling_) {
          cancelling_ = cancel = true;
        } else if (ordered_window<P> && !stopping_ &&
                   (s = take_commit()) != nullptr) {
          commit = true;
        } else if (ready_) {
          s = ready_;

          ready_ = s->link;
          if (!ready_)
            tail_ = nullptr;
        } else if (!stopping_ && !eof_ && !reading_ && free_ && available()) {
          s = free_;

          free_ = s->link;
          if constexpr (has_window<P>)
            s->charge = budget_.reserve();

          reading_ = pull = true;
          report_.peak_occupied = std::max(report_.peak_occupied, ++occupied_);
        } else if ((stopping_ || eof_) && !occupied_) {
          done_ = true;
        } else {
          driving_ = false;
          return;
        }
      }

      if (cancel) {
        cancel_merge(next_);
        stop_.request_stop();
        if constexpr (ordered_window<P>)
          for (std::size_t i = 0; i != slots_.size(); ++i)
            if (auto *discard = std::exchange(slots_[i].pending, nullptr))
              recycle(*discard);
      } else if (commit) {
        if constexpr (asynchronous) {
          launch_publication(*s);
        } else {
          if constexpr (ordered_window<P>)
            std::invoke(process_.commit, *s->item, std::size_t(*s->index));

          recycle(*s);
        }
      } else if (pull)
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
  static consumption_layout layout(std::size_t count) {
    return consumption_slots<slot, Storage>::layout(count);
  }

  static void check(std::size_t count) {
    if (!consumption_fits(count, sizeof(slot)))
      throw std::length_error("bounded_consume storage");
  }

  template <class Receiver>
  consumption_control(Receiver &&receiver, N &&next, P &&process,
                      consumption_limits limits, const Alloc &allocator)
      : receiver_(std::forward<Receiver>(receiver)), next_(std::move(next)),
        process_(std::move(process)),
        slots_(make_slots(limits, Storage(allocator))), budget_(limits) {
    auto *outer = held_permit(execution::get_env(receiver_));
    if (auto *first = first_quota<N>::get(next_);
        outer && first && !std::less<async_semaphore *>{}(outer, first))
      throw std::invalid_argument("child quotas must follow outer quotas");

    held_ = last_permit(next_);
    this->register_retirement(native_poll_environment<R>{&receiver_});
    for (std::size_t i = 0; i != limits.max_inflight; ++i) {
      auto &s = slots_[i];
      s.owner = this;
      s.environment = [](Entry &e) noexcept -> consumption_env<E> {
        auto &self = owner(e);

        return {self.stop_.get_token(),
                *static_cast<slot &>(e).retirement,
                {execution::get_env(self.receiver_)},
                self.held_,
                self.cancellation()};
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
    registration_.emplace(token, cancellation());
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

inline auto consumption_allocator(const auto &receiver) {
  if constexpr (requires {
                  execution::get_allocator(execution::get_env(receiver));
                })
    return execution::get_allocator(execution::get_env(receiver));
  else
    return std::allocator<std::byte>{};
}

template <class Item, class N, class P> struct consumption_sender {
  using sender_concept = sender_tag;
  N next;
  P process;
  std::conditional_t<has_window<P>, consumption_limits, std::size_t> count;

  consumption_limits options() const noexcept {
    if constexpr (has_window<P>)
      return count;
    else
      return consumption_limits{count};
  }

  template <receiver R> consumption_layout slot_requirements() const {
    using Alloc = decltype(consumption_allocator(
        std::declval<const std::decay_t<R> &>()));

    return consumption_control<Item, N, P, std::decay_t<R>, Alloc>::layout(
        options().max_inflight);
  }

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
    auto allocator = consumption_allocator(receiver);

    using Control =
        consumption_control<Item, N, P, std::decay_t<R>, decltype(allocator)>;

    const auto limits = options();
    validate_consumption(limits);
    Control::check(limits.max_inflight);

    return consumption_operation<Control>{std::allocate_shared<Control>(
        allocator, std::forward<R>(receiver), std::move(next),
        std::move(process), limits, allocator)};
  }
};

} // namespace detail

template <detail::consumption_owner Item, class Next, class Process>
  requires std::move_constructible<Next> && std::move_constructible<Process> &&

           std::invocable<Process &, Item &, std::size_t> &&
           sender<detail::pull_sender<Next>> &&
           sender<std::invoke_result_t<Process &, Item &, std::size_t>>
auto bounded_consume(Next next, Process process, std::size_t max_inflight) {
  if (!detail::consumption_fits(max_inflight, 1))
    throw std::invalid_argument("bounded_consume limit must be in [1, 65536]");

  return detail::consumption_sender<Item, Next, Process>{
      std::move(next), std::move(process), max_inflight};
}

template <detail::consumption_owner Item, class Next, class Process,
          class Measure = detail::fixed_reservation,
          class Commit = detail::unordered_delivery>
  requires std::move_constructible<Next> && std::move_constructible<Process> &&
           std::move_constructible<Measure> &&
           std::move_constructible<Commit> &&
           std::invocable<Process &, Item &, std::size_t> &&
           sender<detail::pull_sender<Next>> &&
           sender<std::invoke_result_t<Process &, Item &, std::size_t>> &&
           (std::same_as<Measure, detail::fixed_reservation> ||
            std::is_nothrow_invocable_r_v<std::size_t, Measure &,
                                          const Item &>) &&
           (std::same_as<Commit, detail::unordered_delivery> ||
            detail::async_commit_for<Commit, Item> ||
            (std::is_nothrow_invocable_v<Commit &, Item &, std::size_t> &&
             std::same_as<std::invoke_result_t<Commit &, Item &, std::size_t>,
                          void>))
auto bounded_consume(Next next, Process process, consumption_limits limits,
                     Measure measure = {}, Commit commit = {}) {
  detail::validate_consumption(limits);
  if constexpr (!std::same_as<Measure, detail::fixed_reservation>)
    if (!limits.reserve_per_pull)
      throw std::invalid_argument("measured items require a reservation");

  using Work = detail::window_process<Process, Measure, Commit>;

  return detail::consumption_sender<Item, Next, Work>{
      std::move(next),
      Work{std::move(process), std::move(measure), std::move(commit)}, limits};
}

// Defer even the factory invocation until admission on the scheduler.
// The pump retains the factory through the final retirement notification.
namespace detail {
template <class Sch, class Next> struct admission_factory {
  Sch scheduler;
  Next next;
  auto operator()() &
    requires std::invocable<Next &>
  {
    auto admitted =
        execution::then(execution::schedule(scheduler), []() noexcept {});

    return execution::let_value(std::move(admitted),
                                [this] { return admitted_pull(next); });
  }
};
template <class Sch, class N> struct pull_access<admission_factory<Sch, N>> {
  using grant = typename pull_access<N>::grant;
  static auto make(admission_factory<Sch, N> &source, grant &slot) {
    auto scheduled = execution::then(execution::schedule(source.scheduler),
                                     []() noexcept {});

    return execution::let_value(std::move(scheduled), [&source, &slot] {
      return start_admitted(source.next, slot);
    });
  }
};

template <class N> struct first_quota {
  static async_semaphore *get(const N &) noexcept { return nullptr; }
};
template <class N> struct first_quota<shared_admission<N>> {
  static async_semaphore *get(const shared_admission<N> &source) noexcept {
    return source.private_window ? first_quota<N>::get(source.next)
                                 : source.quota;
  }
};
template <class Sch, class N> struct first_quota<admission_factory<Sch, N>> {
  static async_semaphore *
  get(const admission_factory<Sch, N> &source) noexcept {
    return first_quota<N>::get(source.next);
  }
};
} // namespace detail
template <class Next>
  requires sender<detail::pull_sender<Next>>
auto admit_with(async_semaphore &quota, Next next) {
  // A scheduler hop does not release an earlier permit. Enforce one total
  // order across all nested quotas, including repeated acquisitions.
  if (auto *inner = detail::first_quota<Next>::get(next);
      inner && !std::less<async_semaphore *>{}(&quota, inner))
    throw std::invalid_argument("quotas must be acquired in address order");

  return detail::shared_admission<Next>{&quota, std::move(next)};
}

template <scheduler Sch, class Next>
  requires sender<detail::pull_sender<Next>>
auto admit_on(Sch scheduler, Next next) {
  return detail::admission_factory<Sch, Next>{std::move(scheduler),
                                              std::move(next)};
}

} // namespace flow::execution
