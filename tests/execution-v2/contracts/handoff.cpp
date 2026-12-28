#include "target.hpp"
#include <boost/ut.hpp>
#include <flow/execution/extensions.hpp>
#include <flow/execution/memory.hpp>
#include <functional>
#include <optional>
#include <stop_token>
#include <type_traits>
#include <utility>

#include <array>
#include <atomic>
#include <cstddef>
#include <memory>
#include <new>
#include <span>
#include <thread>
#include <tuple>
#include <variant>

using namespace boost::ut;
namespace ex = flow::execution;
using namespace contract_test;
struct counters {
  std::atomic<int> allocated{0}, freed{0}, attempt{0};
  int fail_on = 0;
};
template <class T> struct tracked_allocator {
  using value_type = T;
  std::shared_ptr<counters> count;
  tracked_allocator(std::shared_ptr<counters> c) noexcept
      : count(std::move(c)) {}
  template <class U>
  tracked_allocator(const tracked_allocator<U> &other) noexcept
      : count(other.count) {}
  T *allocate(std::size_t n) {
    auto attempt = ++count->attempt;
    if (count->fail_on && attempt == count->fail_on)
      throw std::bad_alloc{};
    auto *p = std::allocator<T>{}.allocate(n);
    ++count->allocated;
    return p;
  }
  void deallocate(T *p, std::size_t n) noexcept {
    ++count->freed;
    std::allocator<T>{}.deallocate(p, n);
  }
  template <class U>
  bool operator==(const tracked_allocator<U> &other) const noexcept {
    return count == other.count;
  }
};
struct allocator_env {
  std::shared_ptr<counters> count;
  auto query(ex::get_allocator_t) const noexcept {
    return tracked_allocator<std::byte>{count};
  }
};
struct outcome {
  int calls = 0;
  int value = 0;
  bool preserved = false;
  std::shared_ptr<void> saved;
  bool fallback = false;
  bool source_stopped = false;
  bool cause_stopped = false;
  bool typed = false;
};
struct receiver {
  using receiver_concept = ex::receiver_tag;
  allocator_env environment;
  outcome *output;
  auto get_env() const noexcept { return environment; }
  template <class T> void set_value(T &&value) && noexcept {
    ++output->calls;
    if constexpr (std::same_as<std::remove_cvref_t<T>, int>)
      output->value = value;
    else if constexpr (requires { value.value; })
      output->value = value.value;
    else
      output->value = *value;
  }
  void set_stopped() && noexcept {
    ++output->calls;
    output->value = -1;
  }
  template <class E> void set_error(E &&error) && noexcept {
    ++output->calls;
    if constexpr (std::same_as<std::remove_cvref_t<E>, int>)
      output->value = error;
    if constexpr (requires { error.source_outcome(); }) {
      static_assert(!std::copy_constructible<std::decay_t<E>>);
      static_assert(std::is_nothrow_move_constructible_v<std::decay_t<E>>);
      output->fallback =
          std::holds_alternative<std::exception_ptr>(error.cause());
      std::visit(
          [&](auto &cause) {
            using C = std::remove_cvref_t<decltype(cause)>;
            if constexpr (!std::same_as<C, std::exception_ptr>) {
              if constexpr (std::tuple_size_v<C> == 1)
                output->cause_stopped = true;
              else
                output->typed = !std::get<1>(cause).throws;
            }
          },
          error.cause());
      std::visit(
          [&](auto &packet) {
            using P = std::remove_cvref_t<decltype(packet)>;
            if constexpr (requires { std::tuple_size<P>::value; }) {
              if constexpr (std::tuple_size_v<P> == 1)
                output->source_stopped = true;
              if constexpr (std::tuple_size_v<P> == 2) {
                if constexpr (std::same_as<std::remove_cvref_t<
                                               decltype(std::get<1>(packet))>,
                                           int>)
                  output->preserved = std::get<1>(packet) == 42;
              }
            }
          },
          error.source_outcome());
      // User-owned envelope wrapper. Its allocation is intentionally not a
      // library allocation; the contained packet must retain the tracked
      // allocator.
      output->saved = std::make_shared<std::decay_t<E>>(std::forward<E>(error));
    }
  }
};
template <class S> auto handoff(S &&source, target_scheduler target) {
  return ex::deliver_on_preserving(std::forward<S>(source), target);
}
struct alignas(256) aligned_payload {
  int value = 42;
};

struct failing_source {
  using sender_concept = ex::sender_tag;
  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    return ex::completion_signatures<ex::set_value_t(int)>{};
  }
  template <class R> auto connect(R &&r) && {
    throw failure{};
    return ex::connect(ex::just(42), std::forward<R>(r));
  }
};

struct capture_receiver : receiver {
  bool *moved;
  bool *queried;
  capture_receiver(receiver base, bool &moved, bool &queried)
      : receiver(base), moved(&moved), queried(&queried) {}
  capture_receiver(capture_receiver &&) noexcept = default;
  capture_receiver(const capture_receiver &other)
      : receiver(other), moved(other.moved), queried(other.queried) {
    *moved = true;
    throw failure{};
  }
  struct observation : allocator_env {
    bool *moved;
    bool *queried;
    auto query(ex::get_allocator_t key) const noexcept {
      *queried = !*moved;
      return allocator_env::query(key);
    }
  };
  auto get_env() const noexcept {
    return observation{environment, moved, queried};
  }
};

struct attributed_source {
  using sender_concept = ex::sender_tag;
  allocator_env environment;
  auto get_env() const noexcept { return environment; }
  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    return ex::completion_signatures<ex::set_value_t(int)>{};
  }
  template <class R> auto connect(R &&r) && {
    return ex::connect(ex::just(42), std::forward<R>(r));
  }
};

struct resource_receiver : receiver {
  std::shared_ptr<flow::memory::memory_resource> resource;
  auto get_env() const noexcept {
    return ex::with_memory_resource(environment, resource);
  }
};

struct retiring_receiver : receiver {
  std::function<void()> *retire;
  std::stop_token token;
  auto get_env() const noexcept {
    return ex::env{ex::prop{ex::get_stop_token, token}, environment};
  }
  void set_value(int value) && noexcept {
    auto *out = output;
    (*retire)();
    ++out->calls;
    out->value = value;
  }
};

template <class S> struct connection {
  S source;
  retiring_receiver destination;
  operator ex::connect_result_t<S, retiring_receiver>() {
    return ex::connect(std::move(source), std::move(destination));
  }
};

template <class Environment, class Expected> struct exact_receiver {
  using receiver_concept = ex::receiver_tag;
  Environment env;
  int *calls;
  auto get_env() const noexcept { return env; }
  template <class Actual> void set_value(Actual) && noexcept {
    static_assert(std::same_as<Actual, Expected>);
    ++*calls;
  }
  template <class Error> void set_error(Error &&) && noexcept {
    std::terminate();
  }
};

// A manually resumed target whose connection stores everything inline.
struct resume_slot {
  void *state = nullptr;
  void (*complete)(void *) noexcept = nullptr;
  bool masked = false;
};
struct local_target {
  using scheduler_concept = ex::scheduler_tag;
  resume_slot *slot;
  delivery result;
  auto query(ex::get_forward_progress_guarantee_t) const noexcept {
    return ex::forward_progress_guarantee::weakly_parallel;
  }
  bool operator==(const local_target &) const = default;
  struct sender;
  sender schedule() const noexcept;
};
struct local_target::sender {
  using sender_concept = ex::sender_tag;
  local_target scheduler;
  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    return ex::completion_signatures<ex::set_value_t(), ex::set_error_t(int),
                                     ex::set_stopped_t()>{};
  }
  struct attrs {
    local_target scheduler;
    template <class... E>
    auto query(ex::get_completion_scheduler_t<ex::set_value_t>,
               const E &...) const noexcept {
      return scheduler;
    }
  };
  attrs get_env() const noexcept { return {scheduler}; }
  template <class R> struct operation {
    using operation_state_concept = ex::operation_state_tag;
    local_target target;
    R sink;
    void start() & noexcept {
      *target.slot = {this,
                      [](void *ptr) noexcept {
                        auto &op = *static_cast<operation *>(ptr);
                        switch (op.target.result) {
                        case delivery::value:
                          ex::set_value(std::move(op.sink));
                          return;
                        case delivery::error:
                          ex::set_error(std::move(op.sink), 17);
                          return;
                        case delivery::stopped:
                          ex::set_stopped(std::move(op.sink));
                          return;
                        }
                      },
                      !ex::get_stop_token(ex::get_env(sink)).stop_possible()};
    }
  };
  template <class R> auto connect(R r) const noexcept {
    return operation<R>{scheduler, std::move(r)};
  }
};
inline local_target::sender local_target::schedule() const noexcept {
  return {*this};
}

using backed_sender = decltype(ex::deliver_on_preserving(
    ex::just(aligned_payload{}), local_target{}));
using backed_error = std::variant_alternative_t<
    0, ex::error_types_of_t<backed_sender, allocator_env>>;
struct backed_sink {
  using receiver_concept = ex::receiver_tag;
  allocator_env environment;
  std::optional<backed_error> *failure;
  int *result;
  ex::static_operation **owner;
  auto get_env() const noexcept { return environment; }
  void set_value(aligned_payload &&value) && noexcept {
    *result = value.value;
    (*owner)->reset();
  }
  void set_error(backed_error e) && noexcept {
    failure->emplace(std::move(e));
    ++*result;
    (*owner)->reset();
  }
};

template <class S, class R>
concept checked = requires { ex::static_connection_requirements<S, R>(); };
static_assert(checked<backed_sender, backed_sink>);
static_assert(
    !checked<decltype(handoff(ex::just(42), target_scheduler{})), receiver>);
static_assert(!checked<decltype(ex::deliver_on_preserving(
                           failing_source{}, ex::inline_scheduler{})),
                       receiver>);
static_assert(!checked<backed_sender, capture_receiver &>);

struct allocated_callback {
  using allocator_type = tracked_allocator<std::byte>;
  inline static thread_local bool captured = false;

  allocated_callback() noexcept { captured = false; }
  allocated_callback(std::allocator_arg_t, const allocator_type &,
                     allocated_callback &&) noexcept {
    captured = true;
  }
  allocated_callback(allocated_callback &&) {
    if (captured)
      throw failure{};
  }
  int operator()() const noexcept { return 42; }
};

using callback_handoff = decltype(ex::deliver_on_preserving(
    ex::then(ex::just(), allocated_callback{}), ex::inline_scheduler{}));
static_assert(!checked<callback_handoff, receiver>);

struct stop_sink {
  using receiver_concept = ex::receiver_tag;
  std::stop_token token;
  int *result;
  auto get_env() const noexcept {
    return ex::env{ex::prop{ex::get_stop_token, token}};
  }
  void set_value(int n) && noexcept { *result = n; }
  template <class E> void set_error(E &&) && noexcept { std::terminate(); }
};

int main() {
  "hosted capture propagates a throwing move after allocator construction"_test =
      [] {
        auto count = std::make_shared<counters>();
        outcome output;
        auto source = ex::deliver_on_preserving(
            ex::then(ex::just(), allocated_callback{}), ex::inline_scheduler{});
        try {
          auto op = ex::connect(std::move(source), receiver{{count}, &output});
          ex::start(op);
          // Implementations may elide the move into the callback member.
          expect(output.calls == 1 && output.value == 42);
        } catch (const failure &) {
          expect(output.calls == 0);
        }
        expect(count->allocated == 1 && count->freed == 1);
      };

  "checked handoff rejects invalid regions and retains errors until reuse"_test =
      [] {
        constexpr auto layout =
            ex::static_connection_requirements<backed_sender, backed_sink>()
                .value();
        static_assert(layout.alignment >= alignof(aligned_payload));
        using error = ex::static_storage_error;
        alignas(layout.alignment) std::array<std::byte, layout.bytes + 1> bytes;
        auto span = std::span{bytes};
        auto count = std::make_shared<counters>();
        count->fail_on = 1;
        int result = 0;
        std::optional<backed_error> retained;
        ex::static_operation *owner = nullptr;
        resume_slot slot;
        auto bind = [&](ex::static_operation_storage &storage,
                        delivery channel) {
          auto source = ex::deliver_on_preserving(ex::just(aligned_payload{}),
                                                  local_target{&slot, channel});
          return ex::try_prepare_static_connection(
              storage, std::move(source),
              backed_sink{{count}, &retained, &result, &owner});
        };
        {
          ex::static_operation_storage short_buffer(
              span.first(layout.bytes - 1));
          expect(bind(short_buffer, delivery::value) ==
                 std::unexpected(error::short_backing));
          ex::static_operation_storage unaligned(span.subspan(1));
          expect(bind(unaligned, delivery::value) ==
                 std::unexpected(error::misaligned_backing));
          ex::static_operation_storage overlap(span);
          auto *sink = std::construct_at(
              reinterpret_cast<backed_sink *>(bytes.data()),
              backed_sink{{count}, &retained, &result, &owner});
          auto source =
              ex::deliver_on_preserving(ex::just(aligned_payload{}),
                                        local_target{&slot, delivery::value});
          auto rejected = ex::try_prepare_static_connection(
              overlap, std::move(source), std::move(*sink));
          expect(!rejected && rejected.error() == error::overlaps_storage &&
                 sink->environment.count == count);
          std::destroy_at(sink);
          expect(short_buffer.idle() && unaligned.idle() && overlap.idle() &&
                 !slot.complete);
        }
        ex::static_operation_storage storage(span.first(layout.bytes));
        {
          auto unstarted = bind(storage, delivery::value);
          expect(unstarted && !storage.idle());
        }
        expect(storage.idle() && !slot.complete);
        for (auto channel :
             {delivery::error, delivery::stopped, delivery::value}) {
          result = 0;
          slot = {};
          auto op = bind(storage, channel);
          expect(fatal(op.has_value()));
          owner = &*op;
          ex::start(*op);
          expect(slot.masked && !storage.idle() && result == 0_i);
          expect(bind(storage, channel) == std::unexpected(error::busy));
          expect(fatal(slot.complete != nullptr));
          slot.complete(slot.state);
          if (channel == delivery::value) {
            expect(result == 42_i && storage.idle());
          } else {
            expect(fatal(retained.has_value()));
            expect(result == 1_i && !storage.idle());
            expect(bind(storage, channel) == std::unexpected(error::busy));
            expect(std::get<1>(std::get<1>(retained->source_outcome())).value ==
                   42_i);
            expect(retained->cause().index() ==
                   (channel == delivery::error ? 1u : 2u));
            std::jthread retire([e = std::move(*retained)]() mutable {
              auto local = std::move(e);
              (void)local;
            });
            retire.join();
            retained.reset();
            expect(storage.idle());
          }
        }
        expect(count->attempt.load() == 0_i);
      };
  "checked handoff forwards source stop and masks target stop"_test = [] {
    resume_slot slot;
    std::stop_source stop;
    bool seen = false;
    auto source =
        ex::then(ex::read_env(ex::get_stop_token), [&](auto token) noexcept {
          seen = token == stop.get_token() && token.stop_requested();
          return 42;
        });
    auto sender = ex::deliver_on_preserving(
        std::move(source), local_target{&slot, delivery::value});
    constexpr auto layout =
        ex::static_connection_requirements<decltype(sender), stop_sink>()
            .value();
    alignas(layout.alignment) std::byte bytes[layout.bytes];
    ex::static_operation_storage storage(bytes);
    int result = 0;
    auto op = ex::try_prepare_static_connection(
        storage, std::move(sender), stop_sink{stop.get_token(), &result});
    expect(fatal(op.has_value()));
    stop.request_stop();
    ex::start(*op);
    expect(seen && slot.masked && result == 0_i);
    expect(fatal(slot.complete != nullptr));
    slot.complete(slot.state);
    expect(result == 42_i);
    op->reset();
    expect(storage.idle());
  };
  "read_env sees exactly the environment used for discovery"_test = [] {
    auto check = [](auto env) {
      auto source = ex::read_env(
          []<class E>(const E &) noexcept { return std::type_identity<E>{}; });
      auto sender =
          ex::deliver_on_preserving(std::move(source), ex::inline_scheduler{});
      using Expected =
          ex::value_types_of_t<decltype(sender), decltype(env),
                               std::type_identity_t, std::type_identity_t>;
      int calls = 0;
      auto op =
          ex::connect(std::move(sender),
                      exact_receiver<decltype(env), Expected>{env, &calls});
      ex::start(op);
      expect(calls == 1_i);
      auto second = ex::deliver_on_preserving(
          ex::read_env([]<class E>(const E &) noexcept {
            return std::type_identity<E>{};
          }),
          ex::inline_scheduler{});
      using Sink = exact_receiver<decltype(env), Expected>;
      constexpr auto layout =
          ex::static_connection_requirements<decltype(second), Sink>().value();
      alignas(layout.alignment) std::byte bytes[layout.bytes];
      ex::static_operation_storage storage(bytes);
      auto prepared = ex::try_prepare_static_connection(
          storage, std::move(second), Sink{env, &calls});
      expect(fatal(prepared.has_value()));
      ex::start(*prepared);
      expect(calls == 2_i);
    };
    check(allocator_env{std::make_shared<counters>()});
    check(ex::env<>{});
  };

  static_assert(ex::scheduler<target_scheduler>);
  "one allocation covers control and packet before start"_test = [] {
    auto count = std::make_shared<counters>();
    outcome output;
    bool started = false;
    {
      auto op = ex::connect(handoff(ex::just(42), {delivery::value, &started}),
                            receiver{{count}, &output});
      expect(count->allocated.load() == 1_i && count->attempt.load() == 1_i);
      expect(!started);
      auto before = count->allocated.load();
      ex::start(op);
      expect(count->allocated.load() == before);
      expect(started && output.calls == 1_i && output.value == 42_i);
    }
    expect(count->allocated.load() == count->freed.load());
  };
  "rejected target preserves source beyond operation and across threads"_test =
      [] {
        for (auto channel : {delivery::error, delivery::stopped}) {
          auto count = std::make_shared<counters>();
          outcome output;
          bool started = false;
          {
            auto op = ex::connect(handoff(ex::just(42), {channel, &started}),
                                  receiver{{count}, &output});
            ex::start(op);
            expect(output.calls == 1_i && output.preserved);
            expect(channel == delivery::error ? output.typed
                                              : output.cause_stopped);
          }
          expect(count->allocated.load() == 1_i);
          expect(count->freed.load() ==
                 0_i); // packet still owned by delivery_error
          std::thread retire(
              [saved = std::move(output.saved)]() mutable { saved.reset(); });
          retire.join();
          expect(count->allocated.load() == count->freed.load());
        }
      };
  "child retirement is independent of the retained packet"_test = [] {
    for (bool packet_first : {false, true}) {
      auto count = std::make_shared<counters>();
      outcome output;
      bool started = false;
      std::weak_ptr<int> child, packet;
      {
        auto capture = std::make_shared<int>(42);
        auto payload = std::make_shared<int>(7);
        child = capture;
        packet = payload;
        auto source = ex::then(ex::just(),
                               [keep = std::move(capture),
                                data = std::move(payload)]() mutable noexcept {
                                 (void)keep;
                                 return std::move(data);
                               });
        auto op =
            ex::connect(handoff(std::move(source), {delivery::error, &started}),
                        receiver{{count}, &output});
        ex::start(op);
        expect(output.calls == 1_i && output.saved && !child.expired() &&
               !packet.expired());
        if (packet_first) {
          output.saved.reset();
          expect(packet.expired() && !child.expired());
        }
      }
      expect(child.expired() && packet.expired() == packet_first);
      expect(count->freed.load() == int(packet_first));
      output.saved.reset();
      expect(packet.expired() && count->allocated.load() == 1_i &&
             count->freed.load() == 1_i);
    }
  };
  "allocation failure unwinds before source start"_test = [] {
    auto count = std::make_shared<counters>();
    count->fail_on = 1;
    outcome output;
    bool target_started = false, source_started = false, caught = false;
    auto source = ex::just(42) | ex::then([&](int n) noexcept {
                    source_started = true;
                    return n;
                  });
    try {
      auto op = ex::connect(
          handoff(std::move(source), {delivery::value, &target_started}),
          receiver{{count}, &output});
      (void)op;
    } catch (const std::bad_alloc &) {
      caught = true;
    }
    expect(caught && !target_started && !source_started && output.calls == 0_i);
    expect(count->allocated.load() == count->freed.load());
  };
  "target connection failure unwinds the combined allocation"_test = [] {
    auto count = std::make_shared<counters>();
    outcome output;
    bool started = false, caught = false;
    try {
      auto op =
          ex::connect(handoff(ex::just(42), {delivery::value, &started, true}),
                      receiver{{count}, &output});
      (void)op;
    } catch (const failure &) {
      caught = true;
    }
    expect(caught && !started && output.calls == 0_i);
    expect(count->allocated.load() == count->freed.load());
  };
  "rebind preserves over-aligned payload storage"_test = [] {
    auto count = std::make_shared<counters>();
    outcome output;
    bool started = false;
    {
      auto op = ex::connect(
          handoff(ex::just(aligned_payload{}), {delivery::value, &started}),
          receiver{{count}, &output});
      ex::start(op);
      expect(output.value == 42_i);
    }
    expect(count->allocated.load() == count->freed.load());
  };

  "source connection and receiver capture unwind"_test = [] {
    auto count = std::make_shared<counters>();
    outcome output;
    bool started = false, moved = false, queried = false;
    expect(throws<failure>([&] {
      auto op =
          ex::connect(handoff(failing_source{}, {delivery::value, &started}),
                      receiver{{count}, &output});
      (void)op;
    }));
    expect(count->allocated.load() == 1_i && count->freed.load() == 1_i);
    expect(throws<failure>([&] {
      capture_receiver destination{{{count}, &output}, moved, queried};
      auto op = ex::connect(handoff(ex::just(42), {delivery::value, &started}),
                            destination);
      (void)op;
    }));
    expect(queried && moved && !started && output.calls == 0_i);
    expect(count->allocated.load() == count->freed.load());
  };

  "preserve error and stop even if typed cause construction throws"_test = [] {
    auto check = [](auto source, bool stopped, delivery route) {
      auto count = std::make_shared<counters>();
      outcome output;
      bool started = false;
      auto op = ex::connect(
          handoff(std::move(source), {route, &started, false, nullptr, true}),
          receiver{{count}, &output});
      ex::start(op);
      expect(output.calls == 1_i && started);
      if (route == delivery::value)
        expect(output.value == (stopped ? -1 : 42));
      else {
        expect(output.fallback && output.source_stopped == stopped);
        if (!stopped)
          expect(output.preserved);
      }
    };
    for (auto route : {delivery::value, delivery::error}) {
      check(ex::just_error(42), false, route);
      check(ex::just_stopped(), true, route);
    }
  };

  "pending target masks stop and terminal entry destroys facade"_test = [] {
    auto count = std::make_shared<counters>();
    std::stop_source stop;
    bool started = false, masked = false, source_stop = false;
    outcome output;
    std::function<void()> resume, retire;
    auto source =
        ex::read_env(ex::get_stop_token) | ex::then([&](auto token) noexcept {
          source_stop = token.stop_requested();
          return 42;
        });
    auto sender = handoff(std::move(source), {delivery::value, &started, false,
                                              &resume, false, &masked});
    using S = decltype(sender);
    std::optional<ex::connect_result_t<S, retiring_receiver>> op;
    retire = [&]() noexcept { op.reset(); };
    op.emplace(connection<S>{std::move(sender),
                             {{{count}, &output}, &retire, stop.get_token()}});
    stop.request_stop();
    ex::start(*op);
    expect(started && masked && source_stop && output.calls == 0_i);
    if (resume) {
      std::jthread target(std::move(resume));
    }
    expect(!op && output.calls == 1_i && output.value == 42_i);
    expect(count->allocated.load() == 1_i && count->freed.load() == 1_i);
  };

  "explicit retained overlay wins and outlives operation"_test = [] {
    auto count = std::make_shared<counters>();
    count->fail_on = 1;
    outcome output;
    bool started = false;
    std::weak_ptr<flow::memory::memory_resource> weak;
    {
      auto resource = std::make_shared<flow::memory::system_resource>();
      weak = resource;
      auto op = ex::connect(
          handoff(attributed_source{{count}}, {delivery::error, &started}),
          resource_receiver{{{count}, &output}, std::move(resource)});
      ex::start(op);
    }
    expect(!weak.expired() && count->attempt.load() == 0_i && output.preserved);
    std::jthread retire(
        [saved = std::move(output.saved)]() mutable { saved.reset(); });
    retire.join();
    expect(weak.expired());
  };

  "absent receiver allocator falls back"_test = [] {
    bool started = false;
    struct plain_receiver : receiver {
      ex::env<> get_env() const noexcept { return ex::env<>{}; }
    };
    outcome output;
    auto op = ex::connect(handoff(ex::just(42), {delivery::value, &started}),
                          plain_receiver{{{}, &output}});
    ex::start(op);
    expect(started && output.calls == 1_i && output.value == 42_i);
  };
}
