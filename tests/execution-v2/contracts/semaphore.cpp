#include <array>
#include <barrier>
#include <boost/ut.hpp>
#include <condition_variable>
#include <deque>
#include <flow/execution/extensions.hpp>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <stop_token>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

using namespace boost::ut;
namespace ex = flow::execution;
using ex::async_acquire;
using ex::async_semaphore;
using acquire_sender =
    decltype(async_acquire(std::declval<async_semaphore &>()));
using permit = async_semaphore::permit;
void return_permit(permit) noexcept;

struct stop_env {
  flow::inplace_stop_token token;
  auto query(ex::get_stop_token_t) const noexcept { return token; }
};
struct result {
  int values = 0;
  int stopped = 0;
  std::optional<permit> held;
};
struct receiver {
  using receiver_concept = ex::receiver_tag;
  result *output;
  stop_env environment;
  auto get_env() const noexcept { return environment; }
  void set_value(permit p) && noexcept {
    ++output->values;
    output->held.emplace(std::move(p));
  }
  void set_stopped() && noexcept { ++output->stopped; }
};

struct deleting_receiver {
  using receiver_concept = ex::receiver_tag;
  std::function<void()> *destroy;
  stop_env environment;
  bool *granted = nullptr;
  auto get_env() const noexcept { return environment; }
  void set_value(permit) && noexcept {
    if (granted)
      *granted = true;
    (*destroy)();
  }
  void set_stopped() && noexcept { (*destroy)(); }
};

struct make_operation {
  async_semaphore *semaphore;
  deleting_receiver destination;
  operator ex::connect_result_t<acquire_sender, deleting_receiver>() {
    return ex::connect(async_acquire(*semaphore), std::move(destination));
  }
};

struct event {
  std::mutex mutex;
  std::condition_variable changed;
  bool ready = false;

  void signal() noexcept {
    std::lock_guard lock(mutex);
    ready = true;
    changed.notify_all();
  }

  void wait() noexcept {
    std::unique_lock lock(mutex);
    changed.wait(lock, [this] { return ready; });
  }
};

struct boundary {
  event entered, resume;

  void pause() noexcept {
    entered.signal();
    resume.wait();
  }
};

template <class Token> struct token_receiver {
  using receiver_concept = ex::receiver_tag;
  result *output;
  Token token;
  boundary *registration = nullptr, *detachment = nullptr;
  auto get_env() const noexcept {
    return ex::env{ex::prop{ex::get_stop_token, token}};
  }
  void set_value(permit p) && noexcept {
    ++output->values;
    output->held.emplace(std::move(p));
  }
  void set_stopped() && noexcept { ++output->stopped; }
};

using observed = token_receiver<std::stop_token>;

template <> struct flow::execution::detail::acquire_hooks<observed> {
  static void registered(observed &r) noexcept {
    if (r.registration)
      r.registration->pause();
  }
  static void detached(observed &r) noexcept {
    if (r.detachment)
      r.detachment->pause();
  }
};

template <bool Nothrow> struct registration_token {
  permit *release;
  bool stop;
  bool operator==(const registration_token &) const = default;
  bool stop_possible() const noexcept { return true; }
  bool stop_requested() const noexcept { return stop; }
  template <class F> struct callback_type {
    callback_type(const registration_token &token, F fn) noexcept(Nothrow) {
      if (token.stop)
        fn();
      token.release->reset();
    }
  };
};

struct move_receiver : receiver {
  move_receiver(move_receiver &&) = default;
};
static_assert(!std::invocable<ex::connect_t, acquire_sender, move_receiver &>);
static_assert(!std::invocable<ex::connect_t, acquire_sender,
                              token_receiver<registration_token<false>>>);
static_assert(
    !std::invocable<decltype(ex::get_completion_scheduler<ex::set_stopped_t>),
                    ex::env_of_t<acquire_sender>>);

struct chain {
  int calls = 0;
  int depth = 0;
  bool ordered = true;
  std::thread::id thread = std::this_thread::get_id();
};
struct chain_receiver {
  using receiver_concept = ex::receiver_tag;
  chain *log;
  int index;
  permit *next;
  async_semaphore *closing;

  void set_value(permit p) && noexcept {
    visit(false);
    if (next)
      next->reset();
    p.reset();
    --log->depth;
  }
  void set_stopped() && noexcept {
    visit(true);
    if (closing)
      closing->close();
    --log->depth;
  }
  void visit(bool stopped) noexcept {
    ++log->depth;
    log->ordered &= log->thread == std::this_thread::get_id() &&
                    log->depth == 1 && log->calls == index &&
                    stopped == (closing != nullptr);
    ++log->calls;
  }
};

struct chain_request {
  async_semaphore *semaphore;
  chain_receiver sink;
  operator ex::connect_result_t<acquire_sender, chain_receiver>() {
    return ex::connect(async_acquire(*semaphore), std::move(sink));
  }
};

int main() {
  static_assert(!std::copy_constructible<permit>);
  static_assert(std::is_nothrow_move_constructible_v<permit>);
  static_assert(ex::sender<acquire_sender>);
  static_assert(std::same_as<ex::completion_signatures_of_t<acquire_sender>,
                             ex::completion_signatures<ex::set_value_t(permit),
                                                       ex::set_stopped_t()>>);
  static_assert(
      !std::invocable<decltype(ex::get_completion_scheduler<ex::set_value_t>),
                      ex::env_of_t<acquire_sender>>);

  "long returns and nested close use constant callback depth"_test = [] {
    constexpr int length = 20000;
    using operation = ex::connect_result_t<acquire_sender, chain_receiver>;
    for (bool close : {false, true}) {
      async_semaphore s(1);
      auto first = s.try_acquire().value();
      chain log;
      std::vector<std::optional<operation>> waiters(length);
      int i = 0;
      for (auto &op : waiters) {
        op.emplace(
            chain_request{&s, {&log, i++, nullptr, close ? &s : nullptr}});
        ex::start(*op);
      }
      if (close)
        s.close();
      first.reset();
      expect(log.calls == length && log.ordered && log.depth == 0);
      expect(s.try_acquire().has_value() == !close);
    }
  };
  "a chain across independent semaphores drains on the releasing thread"_test =
      [] {
        constexpr int length = 4096;
        using operation = ex::connect_result_t<acquire_sender, chain_receiver>;
        std::deque<async_semaphore> semaphores;
        std::vector<permit> held(length);
        std::vector<std::optional<operation>> waiters(length);
        chain log;
        for (int i = 0; i < length; ++i) {
          auto &s = semaphores.emplace_back(1);
          held[i] = s.try_acquire().value();
          waiters[i].emplace(chain_request{
              &s, {&log, i, i + 1 < length ? &held[i + 1] : nullptr, nullptr}});
          ex::start(*waiters[i]);
        }
        held.front().reset();
        expect(log.calls == length && log.ordered && log.depth == 0);
        for (auto &s : semaphores)
          expect(s.try_acquire().has_value());
      };
  "a deferred grant survives late stop and close and can delete itself"_test =
      [] {
        async_semaphore s(1);
        auto first = s.try_acquire().value();
        flow::inplace_stop_source source;
        int calls = 0;
        bool deferred = false, granted = false;
        auto trigger = ex::then(async_acquire(s), [&](permit p) noexcept {
          p.reset();
          source.request_stop();
          s.close();
          deferred = calls == 0;
        });
        struct sink {
          using receiver_concept = ex::receiver_tag;
          void set_value() && noexcept {}
          void set_stopped() && noexcept { std::terminate(); }
        };
        auto start = ex::connect(std::move(trigger), sink{});
        using operation =
            ex::connect_result_t<acquire_sender, deleting_receiver>;
        std::optional<operation> op;
        std::function<void()> destroy = [&]() noexcept {
          ++calls;
          op.reset();
        };
        op.emplace(
            make_operation{&s, {&destroy, {source.get_token()}, &granted}});
        ex::start(start);
        ex::start(*op);
        first.reset();
        expect(granted && deferred && calls == 1_i && !op);
      };
  "positive capacity and immediate acquisition"_test = [] {
    expect(throws<std::invalid_argument>([] { async_semaphore invalid(0); }));
    async_semaphore s(1);
    result r;
    auto op = ex::connect(async_acquire(s),
                          token_receiver<ex::never_stop_token>{&r, {}});
    expect(s.try_acquire().has_value());
    ex::start(op);
    expect(r.values == 1_i && !s.try_acquire());
    r.held.reset();
    expect(s.try_acquire().has_value());
    s.close();
    auto late = ex::connect(async_acquire(s), receiver{&r, {}});
    ex::start(late);
    expect(r.stopped == 1_i);
  };

  "registration may release and cancel synchronously"_test = [] {
    for (bool stop : {false, true}) {
      async_semaphore s(1);
      auto held = s.try_acquire().value();
      result r;
      auto op = ex::connect(
          async_acquire(s),
          token_receiver<registration_token<true>>{&r, {&held, stop}});
      ex::start(op);
      expect(r.values == int(!stop) && r.stopped == int(stop));
      r.held.reset();
      expect(s.try_acquire().has_value());
    }
  };

  "stop or release before publication"_test = [] {
    for (bool stop : {false, true}) {
      async_semaphore s(1);
      auto held = s.try_acquire().value();
      result r;
      boundary gate;
      std::stop_source source;
      auto op = ex::connect(async_acquire(s),
                            observed{&r, source.get_token(), &gate});
      std::jthread starter([&] { ex::start(op); });
      gate.entered.wait();
      if (stop)
        source.request_stop();
      held.reset();
      expect(r.values + r.stopped == 0_i);
      gate.resume.signal();
      starter.join();
      expect(r.values == int(!stop) && r.stopped == int(stop));
      r.held.reset();
      expect(s.try_acquire().has_value());
    }
  };

  "each pair has a single winner before callback retirement"_test = [] {
    for (int winner = 0; winner != 3; ++winner)
      for (int loser = 0; loser != 3; ++loser) {
        if (winner == loser)
          continue;
        async_semaphore s(1);
        auto held = s.try_acquire().value();
        std::stop_source source;
        result r;
        boundary gate;
        auto op = ex::connect(async_acquire(s),
                              observed{&r, source.get_token(), nullptr, &gate});
        ex::start(op);
        auto act = [&](int action) {
          if (action == 0)
            held.reset();
          if (action == 1)
            source.request_stop();
          if (action == 2)
            s.close();
        };
        std::jthread thread(act, winner);
        gate.entered.wait();
        act(loser);
        expect(r.values + r.stopped == 0_i);
        gate.resume.signal();
        thread.join();
        expect(r.values == int(winner == 0) && r.stopped == int(winner != 0));
        held.reset();
        r.held.reset();
        expect(s.try_acquire().has_value() == (winner != 2 && loser != 2));
      }
  };

  "independent waiters conserve four permits"_test = [] {
    async_semaphore s(4);
    std::array<std::optional<permit>, 4> held;
    for (auto &p : held)
      p = s.try_acquire();
    std::array<result, 4> results{};
    std::barrier queued(5);
    event done;
    std::vector<std::jthread> threads;
    for (auto &r : results)
      threads.emplace_back([&s, &r, &queued, &done] {
        auto op = ex::connect(async_acquire(s), receiver{&r, {}});
        ex::start(op);
        queued.arrive_and_wait();
        done.wait();
      });
    queued.arrive_and_wait();
    for (auto &p : held)
      p.reset();
    done.signal();
    threads.clear();
    for (auto &r : results) {
      expect(r.values == 1_i && r.stopped == 0_i);
      r.held.reset();
    }
    for (auto &p : held) {
      p = s.try_acquire();
      expect(p.has_value());
    }
    expect(!s.try_acquire());
  };

  "acquire move and exactly one return"_test = [] {
    async_semaphore s(1);
    auto first = s.try_acquire();
    expect(first.has_value());
    expect(!s.try_acquire());
    auto moved = std::move(*first);
    expect(!static_cast<bool>(*first));
    first.reset();
    expect(!s.try_acquire());
    return_permit(std::move(moved));
    expect(s.try_acquire().has_value());
  };
  "FIFO and queued cancellation"_test = [] {
    async_semaphore s(1);
    auto held = s.try_acquire().value();
    flow::inplace_stop_source source;
    result a, b, c;
    auto x = ex::connect(async_acquire(s), receiver{&a, {}});
    auto y = ex::connect(async_acquire(s), receiver{&b, {source.get_token()}});
    auto z = ex::connect(async_acquire(s), receiver{&c, {}});
    ex::start(x);
    ex::start(y);
    ex::start(z);
    source.request_stop();
    expect(b.stopped == 1_i);
    held.reset();
    expect(a.values == 1_i && c.values == 0_i);
    a.held.reset();
    expect(c.values == 1_i);
    c.held.reset();
    expect(s.try_acquire().has_value());
  };
  "permit move assignment returns old ownership"_test = [] {
    async_semaphore a(1), b(1);
    auto x = a.try_acquire();
    auto y = b.try_acquire();
    *x = std::move(*y);
    expect(!static_cast<bool>(*y));
    expect(a.try_acquire().has_value());
    expect(!b.try_acquire());
    x.reset();
    expect(b.try_acquire().has_value());
  };
  "completion reenters semaphore outside lock"_test = [] {
    struct reentrant_receiver {
      using receiver_concept = ex::receiver_tag;
      async_semaphore *semaphore;
      bool *observed;
      auto get_env() const noexcept { return ex::env<>{}; }
      void set_value(permit p) && noexcept {
        auto *s = semaphore;
        auto *result = observed;
        bool exhausted = !s->try_acquire();
        p.reset();
        *result = exhausted && s->try_acquire().has_value();
        s->close();
      }
      void set_stopped() && noexcept { std::terminate(); }
    };
    async_semaphore s(1);
    auto held = s.try_acquire().value();
    bool observed = false;
    auto op = ex::connect(async_acquire(s), reentrant_receiver{&s, &observed});
    ex::start(op);
    held.reset();
    expect(observed);
  };
  "prestop registers before start publication"_test = [] {
    async_semaphore s(1);
    flow::inplace_stop_source source;
    source.request_stop();
    result r;
    auto op = ex::connect(async_acquire(s), receiver{&r, {source.get_token()}});
    ex::start(op);
    expect(r.stopped == 1_i && r.values == 0_i);
    expect(s.try_acquire().has_value());
  };
  "close drains and rejects new acquires"_test = [] {
    async_semaphore s(1);
    auto held = s.try_acquire().value();
    result r;
    auto op = ex::connect(async_acquire(s), receiver{&r, {}});
    ex::start(op);
    s.close();
    s.close();
    expect(r.stopped == 1_i);
    held.reset();
    expect(!s.try_acquire());
  };
  "unstarted destruction has no effect"_test = [] {
    async_semaphore s(1);
    result r;
    {
      auto op = ex::connect(async_acquire(s), receiver{&r, {}});
      (void)op;
    }
    expect(r.values == 0_i && r.stopped == 0_i);
    expect(s.try_acquire().has_value());
  };
  "close prevents grants from reentrant permit release"_test = [] {
    struct close_receiver {
      using receiver_concept = ex::receiver_tag;
      permit *returned;
      int *values;
      int *stops;
      auto get_env() const noexcept { return ex::env<>{}; }
      void set_value(permit) && noexcept { ++*values; }
      void set_stopped() && noexcept {
        auto *p = returned;
        ++*stops;
        if (p)
          p->reset();
      }
    };
    async_semaphore s(1);
    auto held = s.try_acquire().value();
    int values = 0, stops = 0;
    auto a =
        ex::connect(async_acquire(s), close_receiver{&held, &values, &stops});
    auto b =
        ex::connect(async_acquire(s), close_receiver{nullptr, &values, &stops});
    ex::start(a);
    ex::start(b);
    s.close();
    expect(values == 0_i && stops == 2_i);
  };
  "release stop and close choose one completion"_test = [] {
    for (int i = 0; i != 128; ++i) {
      async_semaphore s(1);
      auto held = s.try_acquire().value();
      flow::inplace_stop_source source;
      result r;
      auto op =
          ex::connect(async_acquire(s), receiver{&r, {source.get_token()}});
      ex::start(op);
      std::barrier gate(4);
      std::thread a([&] {
        gate.arrive_and_wait();
        held.reset();
      });
      std::thread b([&] {
        gate.arrive_and_wait();
        source.request_stop();
      });
      std::thread c([&] {
        gate.arrive_and_wait();
        s.close();
      });
      gate.arrive_and_wait();
      a.join();
      b.join();
      c.join();
      expect(r.values + r.stopped == 1_i);
      r.held.reset();
    }
  };
  "terminal entry may destroy the operation"_test = [] {
    for (bool stop : {false, true}) {
      async_semaphore s(1);
      flow::inplace_stop_source source;
      std::optional<permit> held;
      if (stop)
        held = s.try_acquire();
      int calls = 0;
      std::function<void()> destroy;
      using operation = ex::connect_result_t<acquire_sender, deleting_receiver>;
      std::optional<operation> op;
      destroy = [&]() noexcept {
        ++calls;
        op.reset();
      };
      op.emplace(make_operation{&s, {&destroy, {source.get_token()}}});
      ex::start(*op);
      if (stop)
        source.request_stop();
      expect(!op && calls == 1_i);
      held.reset();
      expect(s.try_acquire().has_value());
    }
  };
}
