#include <flow/stop_token.hpp>

#include <boost/ut.hpp>

#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <latch>
#include <memory>
#include <optional>
#include <stop_token>
#include <thread>
#include <type_traits>
#include <utility>

namespace {

// Only the retiring thread installs a probe. No callback-to-retirer edge
// is added in the publication case.
struct wait_probe {
  std::latch &release;
  std::latch *next;
  int visits = 0;
};

thread_local wait_probe *current_probe = nullptr;

} // namespace

namespace flow::detail {

stop_registration *
observe_stop_wait(const std::atomic<stop_registration *> &running,
                  stop_registration *key) noexcept {
  auto *probe = current_probe;

  if (probe == nullptr || ++probe->visits != 1 || key == nullptr ||
      running.load(std::memory_order_relaxed) != key) {
    std::abort();
  }

  // This is an argument of the actual wait, after unlocking the source.
  probe->release.count_down();

  if (probe->next != nullptr) {
    probe->next->wait();

    const auto *other = running.load(std::memory_order_relaxed);

    if (other == nullptr || other == key) {
      std::abort();
    }
  }

  return key;
}

} // namespace flow::detail

namespace {

namespace sf = flow;

struct callback {
  int &count;

  void operator()() && noexcept { ++count; }
};

struct capture_error : std::exception {};

struct throwing_capture {
  explicit throwing_capture(int) noexcept(false) {
#if defined(__cpp_exceptions)
    throw capture_error{};
#endif
  }
  void operator()() && noexcept { std::abort(); }
};

struct env {
  sf::inplace_stop_token token;

  sf::inplace_stop_token query(sf::get_stop_token_t) const & noexcept {
    return token;
  }
};

static_assert(sf::stoppable_token<sf::inplace_stop_token>);
static_assert(!sf::unstoppable_token<sf::inplace_stop_token>);
static_assert(sf::unstoppable_token<sf::never_stop_token>);

// C++26 adds callback_type to std::stop_token.
template <class T>
concept has_callback_type =
    requires { typename T::template callback_type<callback>; };

static_assert(sf::stoppable_token<std::stop_token> ==
              has_callback_type<std::stop_token>);
static_assert(!sf::stoppable_token<sf::inplace_stop_token &>);
static_assert(
    std::same_as<sf::stop_callback_for_t<sf::inplace_stop_token, callback>,
                 sf::inplace_stop_callback<callback>>);
static_assert(std::same_as<sf::stop_token_of_t<env>, sf::inplace_stop_token>);
static_assert(std::same_as<sf::stop_token_of_t<int>, sf::never_stop_token>);
static_assert(!sf::get_stop_token(0).stop_possible());
static_assert(!sf::never_stop_token::stop_requested());
static_assert(
    std::same_as<sf::inplace_stop_callback<callback>::callback_type, callback>);
static_assert(!std::is_move_constructible_v<sf::inplace_stop_source>);
static_assert(!std::is_copy_assignable_v<sf::inplace_stop_source>);
static_assert(!std::is_move_assignable_v<sf::inplace_stop_callback<callback>>);
static_assert(
    !std::is_copy_constructible_v<sf::inplace_stop_callback<callback>>);
static_assert(
    std::is_nothrow_constructible_v<sf::inplace_stop_callback<callback>,
                                    sf::inplace_stop_token, callback>);
static_assert(!std::is_nothrow_constructible_v<
              sf::inplace_stop_callback<throwing_capture>,
              sf::inplace_stop_token, int>);
static_assert(std::is_nothrow_constructible_v<
              sf::stop_callback_for_t<sf::never_stop_token, callback>,
              sf::never_stop_token, int>);

constinit sf::inplace_stop_source constant_initialized_source;
constexpr auto constant_token = constant_initialized_source.get_token();
static_assert(constant_token != sf::inplace_stop_token{});

using boost::ut::expect;

void token_and_callback_lifecycle() {
  sf::inplace_stop_source source;

  sf::inplace_stop_source other;

  sf::inplace_stop_token empty;

  auto token = source.get_token();

  expect(source.stop_possible() && !source.stop_requested());

  expect(token.stop_possible() && !token.stop_requested());

  expect(!empty.stop_possible() && !empty.stop_requested());

  expect(token != other.get_token());
  empty.swap(token);
  expect(token == sf::inplace_stop_token{} && empty == source.get_token());
  expect(sf::get_stop_token(env{empty}) == empty);

  int calls = 0;
  const sf::stop_callback_for_t<sf::never_stop_token, callback> never(
      sf::never_stop_token{}, callback{calls});
  const sf::inplace_stop_callback disengaged(token, callback{calls});
  {
    const sf::inplace_stop_callback removed(empty, callback{calls});
  }

  const sf::inplace_stop_callback registered(empty, callback{calls});
  expect(calls == 0);
  expect(source.request_stop() && calls == 1);
  expect(source.stop_requested() && empty.stop_requested() &&
         empty.stop_possible());
  expect(!source.request_stop() && calls == 1);

  const auto registering_thread = std::this_thread::get_id();
  bool ran_on_registering_thread = false;
  const sf::inplace_stop_callback late(empty, [&] {
    ran_on_registering_thread =
        std::this_thread::get_id() == registering_thread;

    ++calls;
  });
  expect(calls == 2);
  expect(ran_on_registering_thread);
}

void reentrant_self_removal() {
  sf::inplace_stop_source source;
  const auto token = source.get_token();

  int calls = 0;
  bool nested_stop_result = true;
  bool nested_called = false;

  struct remove_self;

  using registration = sf::inplace_stop_callback<remove_self>;

  struct remove_self {
    void operator()() && noexcept {
      // Reset destroys this callable, so bind all external state first.
      auto &owner = slot;
      auto &count = calls;
      auto &stop = source;
      auto &stop_result = nested_stop_result;
      auto &was_called = nested_called;

      owner.reset();

      stop_result = stop.request_stop();
      const sf::inplace_stop_callback nested(stop.get_token(), callback{count});

      was_called = count == 1;
    }

    std::unique_ptr<registration> &slot;
    sf::inplace_stop_source &source;
    int &calls;
    bool &nested_stop_result;
    bool &nested_called;
  };

  std::unique_ptr<registration> slot;
  slot = std::make_unique<registration>(
      token,
      remove_self{slot, source, calls, nested_stop_result, nested_called});
  expect(source.request_stop() && !slot && calls == 1);
  expect(!nested_stop_result);
  expect(nested_called);
}

void immediate_callback_outlives_source() {
  int calls = 0;

  std::unique_ptr<sf::inplace_stop_callback<callback>> late;
  {
    sf::inplace_stop_source source;
    expect(source.request_stop());
    late = std::make_unique<sf::inplace_stop_callback<callback>>(
        source.get_token(), callback{calls});
    expect(calls == 1);
  }

  late.reset();
}

#if defined(__cpp_exceptions)
void failed_callable_construction_does_not_register() {
  sf::inplace_stop_source source;

  bool caught = false;

  try {
    const sf::inplace_stop_callback<throwing_capture> registration(
        source.get_token(), 0);
  } catch (const capture_error &) {
    caught = true;
  }

  expect(caught && source.request_stop());
}
#endif

enum class transition : unsigned char { remove_pending, run_next };

struct retirement_state {
  std::atomic<int> first{-1};
  std::latch release{1};
  std::latch next{1};
  std::latch retired{1};
  std::array<int, 2> calls{};
  std::array<int, 2> at_destruction{-1, -1};
  std::atomic<int> published{0};
};

struct slot_info {
  retirement_state &state;
  int index;
};

struct tracked_callback {
  explicit tracked_callback(slot_info init) noexcept : info(init) {}
  tracked_callback(const tracked_callback &) = delete;

  ~tracked_callback() {
    info.state.at_destruction[info.index] =
        info.state.published.load(std::memory_order_relaxed);
  }

  void operator()() && noexcept {
    // All subsequent accesses are to the external fixture, even if a
    // broken deregistration destroys the callable prematurely.
    auto [state, index] = info;

    ++state.calls[index];

    if (state.first.load(std::memory_order_relaxed) == -1) {
      state.first.store(index, std::memory_order_release);
      state.first.notify_one();

      state.release.wait();

      state.published.store(42, std::memory_order_relaxed);
    } else {
      state.next.count_down();

      state.retired.wait();
    }
  }

  slot_info info;
};

void concurrent_retirement(transition mode) {
  sf::inplace_stop_source source;
  const auto token = source.get_token();

  retirement_state state;
  using registration = sf::inplace_stop_callback<tracked_callback>;

  std::array<std::optional<registration>, 2> slots;
  slots[0].emplace(token, slot_info{state, 0});
  slots[1].emplace(token, slot_info{state, 1});

  bool requested = false;
  std::thread requester([&] { requested = source.request_stop(); });

  state.first.wait(-1, std::memory_order_relaxed);

  const int running = state.first.load(std::memory_order_acquire);
  const int other = 1 - running;
  const bool stopped = token.stop_requested();
  const bool repeated = source.request_stop();

  // Registration after the request is synchronous even during notification.
  const auto registering = std::this_thread::get_id();
  int late_calls = 0;
  std::thread::id called_on;
  bool immediate = false;
  {
    const sf::inplace_stop_callback late(token, [&] {
      ++late_calls;
      called_on = std::this_thread::get_id();
    });

    immediate = late_calls == 1 && called_on == registering;
  }

  const bool handoff = mode == transition::run_next;

  if (!handoff) {
    slots[other].reset();
  }

  // In the handoff case, force wait(A) to see B, missing the interim null.
  // B cannot finish until A has been retired.
  wait_probe probe{state.release, handoff ? &state.next : nullptr};
  current_probe = &probe;

  slots[running].reset();

  current_probe = nullptr;
  const int observed = state.published.load(std::memory_order_relaxed);

  if (probe.visits == 0) {
    // A missing wait must fail assertions without stranding the requester.
    state.release.count_down();
  }

  state.retired.count_down();

  requester.join();

  expect(probe.visits == 1);
  // Only the pending-removal case isolates publication through wait.
  // In the handoff case, entering B also synchronizes with the probe.
  expect(state.at_destruction[running] == 42);
  expect(observed == 42);
  expect(requested && stopped && !repeated);
  expect(immediate && late_calls == 1);
  expect(state.calls[running] == 1);
  expect(state.calls[other] == (handoff ? 1 : 0));

  slots[other].reset();

  expect(state.at_destruction[other] == (handoff ? 42 : 0));
}

void self_removal_continues_notification() {
  sf::inplace_stop_source source;

  struct remove_self;
  using registration = sf::inplace_stop_callback<remove_self>;

  struct record {
    std::unique_ptr<registration> slot;
    int calls = 0;
    int destroyed = 0;
    bool resumed = false;
  };

  struct remove_self {
    explicit remove_self(record &owner) noexcept : entry(owner) {}
    remove_self(const remove_self &) = delete;
    ~remove_self() { ++entry.destroyed; }

    void operator()() && noexcept {
      auto &outside = entry;

      ++outside.calls;
      outside.slot.reset();

      outside.resumed = outside.destroyed == 1;
    }

    record &entry;
  };

  std::array<record, 2> entries{};

  for (auto &entry : entries) {
    entry.slot = std::make_unique<registration>(source.get_token(), entry);
  }

  expect(source.request_stop());
  expect(!source.request_stop());

  for (const auto &entry : entries) {
    expect(!entry.slot && entry.calls == 1);
    expect(entry.resumed && entry.destroyed == 1);
  }
}

void stop_during_construction() {
  sf::inplace_stop_source source;
  const auto token = source.get_token();

  struct control {
    std::latch constructing{1};
    std::latch stopped{1};
    std::thread::id called_on;
    int calls = 0;
  };

  struct delayed {
    explicit delayed(control &outer) noexcept : state(outer) {
      state.constructing.count_down();

      state.stopped.wait();
    }

    void operator()() && noexcept {
      state.called_on = std::this_thread::get_id();
      ++state.calls;
    }

    control &state;
  };

  control state;
  bool requested = false;
  std::thread requester([&] {
    state.constructing.wait();

    requested = source.request_stop();

    state.stopped.count_down();
  });

  // The request completes inside callable construction, before try_register.
  const sf::inplace_stop_callback<delayed> slot(token, state);
  const bool immediate =
      state.calls == 1 && state.called_on == std::this_thread::get_id();

  requester.join();

  expect(requested && immediate);
  expect(!source.request_stop() && state.calls == 1);
}

void registration_races_stop() {
  for (int attempt = 0; attempt < 100; ++attempt) {
    sf::inplace_stop_source source;
    const auto token = source.get_token();

    std::latch ready(2);

    std::atomic<bool> winner{false};

    int calls = 0;

    std::thread requester([&] {
      ready.arrive_and_wait();

      winner.store(source.request_stop(), std::memory_order_relaxed);
    });
    ready.arrive_and_wait();

    const sf::inplace_stop_callback registration(token, callback{calls});

    const bool main_won = source.request_stop();

    requester.join();

    expect(winner.load(std::memory_order_relaxed) != main_won);

    expect(calls == 1);
  }
}

void observes_request_publication() {
  sf::inplace_stop_source source;
  const auto token = source.get_token();

  int published = 0;
  bool requested = false;
  std::thread requester([&] {
    published = 42;

    requested = source.request_stop();
  });

  while (!token.stop_requested()) {
    std::this_thread::yield();
  }

  expect(published == 42);

  requester.join();
  expect(requested);
}

void completed_retirement_ignores_next_callback() {
  sf::inplace_stop_source source;
  const auto token = source.get_token();

  std::latch second_invoked(1);

  std::latch retired(1);

  std::atomic<int> first{0};
  auto notify = [&](int id) {
    if (first.load(std::memory_order_relaxed) == 0) {
      first.store(id, std::memory_order_release);
    } else {
      second_invoked.count_down();

      retired.wait();
    }
  };
  auto notify_one = [&] { notify(1); };
  auto notify_two = [&] { notify(2); };

  std::optional<sf::inplace_stop_callback<decltype(notify_one)>> one(
      std::in_place, token, notify_one);
  std::optional<sf::inplace_stop_callback<decltype(notify_two)>> two(
      std::in_place, token, notify_two);

  bool requested = false;
  std::thread requester([&] { requested = source.request_stop(); });

  second_invoked.wait();

  if (first.load(std::memory_order_acquire) == 1) {
    one.reset();
  } else {
    two.reset();
  }

  retired.count_down();

  requester.join();
  expect(requested);
}

} // namespace

int main(int argc, const char **argv) {
  using namespace boost::ut;
  [[maybe_unused]] suite stop = [] {
    "stop/token and callback lifecycle"_test = token_and_callback_lifecycle;

    "stop/reentrant self removal"_test = reentrant_self_removal;

    "stop/immediate callback outlives source"_test =
        immediate_callback_outlives_source;
#if defined(__cpp_exceptions)
    "stop/failed callable construction does not register"_test =
        failed_callable_construction_does_not_register;
#endif
    "stop/retire active and unlink pending"_test = [] {
      concurrent_retirement(transition::remove_pending);
    };

    "stop/retire active across handoff"_test = [] {
      concurrent_retirement(transition::run_next);
    };

    "stop/self removal continues notification"_test =
        self_removal_continues_notification;

    "stop/request during construction"_test = stop_during_construction;

    "stop/registration races stop"_test = registration_races_stop;

    "stop/request publication"_test = observes_request_publication;

    "stop/completed retirement ignores next callback"_test =
        completed_retirement_ignores_next_callback;
  };

#if defined(__cpp_exceptions)
  try {
    return cfg<override>.run({.argc = argc, .argv = argv});
  } catch (const std::exception &error) {
    std::fprintf(stderr, "Stop test failed: %s\n", error.what());
    return EXIT_FAILURE;
  }
#else
  return cfg<override>.run({.argc = argc, .argv = argv});
#endif
}
