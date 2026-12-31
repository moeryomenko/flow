#include "route-fixture.hpp"

#include <flow/execution/extensions.hpp>

#include <algorithm>
#include <array>
#include <concepts>
#include <cstddef>
#include <exception>
#include <thread>
#include <tuple>
#include <type_traits>
#include <utility>

namespace {
namespace ex = flow::execution;
using boost::ut::expect;
using routing::scheduler;
using value = ex::set_value_t;
using error = ex::set_error_t;
using stopped = ex::set_stopped_t;

enum class step { primary, cleanup, acquire, use, release, downstream };
enum class phase {
  factory,
  connect,
  start,
  returned,
  complete,
  captured,
  retired,
  receive
};
enum class channel { success, failure, stop, capture };
enum class site { parent, a, b, c, absent };

struct event {
  step child;
  phase action;
  site where;
  channel result;
  site visible;
};

struct trace {
  std::array<ex::run_loop, 4> loops;
  std::array<event, 48> events{};
  std::size_t count{};
  site current = site::parent;
  site inherited = site::absent;
  int reads = 0;
  bool defer_retirement = false;
  bool live = false;
  bool released_live = false;
  int payload = 0;
  flow::native_detail::detail::child_retirement *hold = nullptr;

  scheduler at(site id) {
    return loops[std::to_underlying(id)].get_scheduler();
  }

  template <class E> site visible(const E &e) {
    if constexpr (requires { ex::get_start_scheduler(e); }) {
      for (auto id : {site::parent, site::a, site::b, site::c})
        if (ex::get_start_scheduler(e) == at(id))
          return id;
      std::terminate();
    }
    return site::absent;
  }

  void record(step child, phase action, channel result,
              site seen = site::absent) {
    events.at(count++) = {child, action, current, result, seen};
  }

  // Drive one queue to completion before opening the next. The joins also
  // serialize access to the trace, including reentrant terminal calls.
  void drain(site id) {
    auto &loop = loops[std::to_underlying(id)];
    loop.finish();
    std::jthread driver([&] {
      current = id;
      loop.run();
      current = site::parent;
    });
  }

  std::size_t find(step child, phase action) const {
    for (std::size_t i = 0; i < count; ++i)
      if (events[i].child == child && events[i].action == action)
        return i;
    return count;
  }

  int calls(step child, phase action) const {
    return std::count_if(events.begin(), events.begin() + count, [=](event e) {
      return e.child == child && e.action == action;
    });
  }

  void check(step child, phase action, site where,
             site seen = site::absent) const {
    expect(calls(child, action) == 1);
    auto e = events.at(find(child, action));
    expect(e.where == where);
    expect(e.visible == seen);
  }
};

struct handle {
  trace *log;
  explicit handle(trace &t) : log(&t) { log->live = true; }
  handle(handle &&other) noexcept : log(std::exchange(other.log, nullptr)) {}
  ~handle() {
    if (log)
      log->live = false;
  }
};

struct saved_result {
  trace *log;
  explicit saved_result(trace *t) noexcept : log(t) {}
  saved_result(saved_result &&other) noexcept : log(other.log) {
    log->record(step::use, phase::captured, channel::success);
  }
};

using use_result =
    ex::completion_signatures<value(saved_result), error(int), stopped()>;

struct fault {};
struct throwing {
  throwing() = default;
  throwing(const throwing &) { throw fault{}; }
  throwing(throwing &&) noexcept = default;
};

struct attributes {
  scheduler target;
  template <class Tag>
  scheduler query(ex::get_completion_scheduler_t<Tag>) const noexcept {
    return target;
  }
};

template <step Child, class Signatures, bool Throws = false> struct work {
  using sender_concept = ex::sender_tag;
  trace *log;
  site target;
  channel result;

  auto get_env() const noexcept { return attributes{log->at(target)}; }
  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    return Signatures{};
  }

  template <class R> struct delivery {
    using receiver_concept = ex::receiver_tag;
    trace *log;
    channel result;
    R *receiver;

    void set_value() && noexcept {
      log->record(Child, phase::complete, result);
      if constexpr (Child == step::release)
        log->released_live &= log->live;
      if constexpr (ex::detail::count_signatures<error, Signatures> != 0) {
        if (result == channel::failure)
          return ex::set_error(std::move(*receiver), int(Child) + 10);
      }
      if constexpr (ex::detail::count_signatures<stopped, Signatures> != 0) {
        if (result == channel::stop)
          return ex::set_stopped(std::move(*receiver));
      }
      if constexpr (ex::detail::count_signatures<value, Signatures> == 0) {
        std::terminate();
      } else if constexpr (std::same_as<Signatures, use_result>) {
        ex::set_value(std::move(*receiver), saved_result(log));
      } else if constexpr (Child == step::acquire) {
        ex::set_value(std::move(*receiver), handle(*log));
      } else if constexpr (Child == step::cleanup || Child == step::release) {
        ex::set_value(std::move(*receiver));
      } else if constexpr (std::same_as<Signatures, ex::completion_signatures<
                                                        value(throwing &)>>) {
        throwing object;
        ex::set_value(std::move(*receiver), object);
      } else {
        ex::set_value(std::move(*receiver), 42);
      }
    }
  };

  template <class R> struct operation {
    using operation_state_concept = ex::operation_state_tag;
    trace *log;
    channel result;
    site target;
    using scheduled =
        ex::connect_result_t<decltype(ex::schedule(std::declval<scheduler>())),
                             delivery<R>>;
    R receiver;
    scheduled queued;

    operation(work input, R r) noexcept
        : log(input.log), result(input.result), target(input.target),
          receiver(std::move(r)),
          queued(ex::connect(ex::schedule(log->at(target)),
                             delivery<R>{log, result, &receiver})) {}

    ~operation() {
      if constexpr (Child == step::use)
        log->record(Child, phase::retired, result);
    }

    void start() & noexcept {
      log->record(Child, phase::start, result,
                  log->visible(ex::get_env(receiver)));
      if constexpr (Child == step::release)
        log->released_live = log->live;
      if (target == site::parent)
        ex::set_value(delivery<R>{log, result, &receiver});
      else
        ex::start(queued);
      if constexpr (Child == step::use)
        log->record(Child, phase::returned, result);
    }
  };

  template <class R> auto connect(R r) && noexcept(!Throws) {
    log->record(Child, phase::connect, result, log->visible(ex::get_env(r)));
    if constexpr (Throws)
      throw fault{};
    if constexpr (Child == step::use) {
      auto &hold = ex::get_env(r).query(ex::detail::retirement_query{});
      if (log->defer_retirement) {
        hold.retain();
        log->hold = &hold;
      }
    }
    return operation<R>{*this, std::move(r)};
  }
};

struct sink {
  using receiver_concept = ex::receiver_tag;
  trace *log;
  auto get_env() const noexcept {
    return ex::prop{ex::get_start_scheduler, log->at(site::parent)};
  }
  void set_value(int n) && noexcept { finish(channel::success, n); }
  void set_value(saved_result &&saved) && noexcept {
    finish(channel::success, saved.log == log ? 42 : -1);
  }
  void set_value(throwing) && noexcept { std::terminate(); }
  void set_error(int n) && noexcept { finish(channel::failure, n); }
  void set_error(std::exception_ptr p) && noexcept {
    try {
      std::rethrow_exception(p);
    } catch (fault &) {
      finish(channel::capture, -1);
    }
  }
  void set_stopped() && noexcept { finish(channel::stop, 0); }
  void finish(channel c, int n) {
    log->payload = n;
    log->record(step::downstream, phase::receive, c);
  }
};

struct read_start {
  trace *log;
  template <class E> int operator()(const E &env) const noexcept {
    ++log->reads;
    log->inherited = log->visible(env);
    return 17;
  }
};

template <class Tag, class S> auto observe(trace &t, S s) {
  auto query = [&](auto &...) { return ex::read_env(read_start{&t}); };
  if constexpr (std::same_as<Tag, value>)
    return ex::let_value(std::move(s), query);
  else if constexpr (std::same_as<Tag, error>)
    return ex::let_error(std::move(s), query);
  else
    return ex::let_stopped(std::move(s), query);
}

template <class Tag, class S>
void published(trace &t, const S &source, site expected) {
  auto env = sink{&t}.get_env();
  constexpr auto get = ex::get_completion_scheduler<Tag>;
  if constexpr (requires { get(ex::get_env(source), env); }) {
    expect(expected != site::absent);
    if (expected != site::absent)
      expect(get(ex::get_env(source), env) == t.at(expected));
  } else {
    expect(expected == site::absent);
  }
}

template <class S>
void run(trace &t, S source, site final, channel result, int payload) {
  expect(t.count == 0u);
  auto op = ex::connect(std::move(source), sink{&t});
  ex::start(op);
  t.drain(site::a);
  t.drain(site::b);
  if (t.hold) {
    expect(t.calls(step::release, phase::start) == 0);
    t.hold->release();
  }
  t.drain(site::c);
  t.check(step::downstream, phase::receive, final);
  expect(t.events[t.find(step::downstream, phase::receive)].result == result);
  expect(t.payload == payload);
}

using success = ex::completion_signatures<value()>;
using number = ex::completion_signatures<value(int)>;
using failure = ex::completion_signatures<error(int)>;
using stop = ex::completion_signatures<stopped()>;
using capture = ex::completion_signatures<value(throwing &)>;

template <class Primary, class Cleanup, class Out, class F>
void check_finally(F adaptor, channel input, channel cleanup, channel output,
                   int payload, site final = site::b) {
  trace t;
  auto s = adaptor(work<step::primary, Primary>{&t, site::a, input},
                   work<step::cleanup, Cleanup>{&t, site::b, cleanup});
  published<Out>(t, s, final);
  run(t, std::move(s), final, output, payload);
  trace inherited;
  auto child =
      adaptor(work<step::primary, Primary>{&inherited, site::a, input},
              work<step::cleanup, Cleanup>{&inherited, site::b, cleanup});
  run(inherited, observe<Out>(inherited, std::move(child)), final,
      channel::success, 17);
  expect(inherited.reads == 1);
  expect(inherited.inherited == final);
  t.check(step::primary, phase::start, site::parent, site::parent);
  t.check(step::primary, phase::complete, site::a);
  t.check(step::cleanup, phase::connect, site::parent, site::a);
  if (final == site::b) {
    t.check(step::cleanup, phase::start, site::a, site::a);
    t.check(step::cleanup, phase::complete, site::b);
  } else {
    expect(t.calls(step::cleanup, phase::start) == 0);
  }
}
using acquisition =
    ex::completion_signatures<value(handle), error(int), stopped()>;

using release_result = ex::completion_signatures<value(), error(int)>;

enum class setup { normal, factory, connect };

template <setup Mode = setup::normal, bool OnlyAcquire = false>
void check_resource(channel acquired, channel used, channel released,
                    site use_site = site::b, site release_site = site::c,
                    bool hold = false) {
  trace t;
  t.defer_retirement = hold;
  using Use = std::conditional_t<OnlyAcquire, number, use_result>;
  using Release = std::conditional_t<OnlyAcquire, success, release_result>;
  auto s = ex::with_resource(
      work<step::acquire, acquisition>{&t, site::a, acquired},
      [&](handle &) noexcept(Mode != setup::factory) {
        t.record(step::use, phase::factory, used);
        if constexpr (Mode == setup::factory)
          throw fault{};
        return work<step::use, Use, Mode == setup::connect>{&t, use_site, used};
      },
      [&](handle &) noexcept {
        t.record(step::release, phase::factory, released);
        return work<step::release, Release>{&t, release_site, released};
      });
  published<value>(t, s, site::absent);
  published<error>(t, s, OnlyAcquire ? site::a : site::absent);
  published<stopped>(t, s, OnlyAcquire ? site::a : site::absent);
  const bool early = acquired != channel::success;
  const auto use_return = Mode == setup::normal ? used : channel::capture;
  const auto final = early                          ? acquired
                     : released == channel::failure ? released
                                                    : use_return;
  const auto expected = early ? 12 : released == channel::failure ? 14 : 13;
  const auto start = hold ? site::parent
                     : Mode != setup::normal || use_site == site::parent
                         ? site::a
                         : use_site;
  run(t, std::move(s),
      early                          ? site::a
      : release_site == site::parent ? start
                                     : release_site,
      final,
      final == channel::success   ? 42
      : final == channel::failure ? expected
      : final == channel::stop    ? 0
                                  : -1);
  t.check(step::acquire, phase::start, site::parent, site::parent);
  t.check(step::acquire, phase::complete, site::a);
  expect(!t.live);
  if (early) {
    expect(t.calls(step::release, phase::factory) == 0);
    expect(t.calls(step::use, phase::factory) == 0);
    return;
  }
  t.check(step::release, phase::factory, site::a);
  t.check(step::release, phase::connect, site::a);
  t.check(step::use, phase::factory, site::a);
  expect(t.find(step::release, phase::connect) <
         t.find(step::use, phase::factory));
  t.check(step::release, phase::start, start);
  expect(t.released_live);
  t.check(step::release, phase::complete,
          release_site == site::parent ? start : release_site);
  if constexpr (Mode != setup::factory)
    t.check(step::use, phase::connect, site::a, site::a);
  if constexpr (Mode == setup::normal) {
    t.check(step::use, phase::start, site::a, site::a);
    t.check(step::use, phase::complete,
            use_site == site::parent ? site::a : use_site);
    if (used == channel::success && !OnlyAcquire)
      expect(t.find(step::use, phase::captured) <
             t.find(step::release, phase::start));
    for (auto action : {phase::returned, phase::complete, phase::retired})
      expect(t.find(step::use, action) < t.find(step::release, phase::start));
  } else {
    expect(t.calls(step::use, phase::start) == 0);
  }
}
} // namespace

int main() {
  using namespace boost::ut;
  "C1 and C2 cleanup forwards or supersedes exactly once"_test = [] {
    auto verify = [](auto f) {
      check_finally<number, success, value>(
          f, channel::success, channel::success, channel::success, 42);
      check_finally<failure, success, error>(
          f, channel::failure, channel::success, channel::failure, 10);
      check_finally<stop, success, stopped>(f, channel::stop, channel::success,
                                            channel::stop, 0);
      check_finally<number, failure, error>(
          f, channel::success, channel::failure, channel::failure, 11);
      check_finally<number, stop, stopped>(f, channel::success, channel::stop,
                                           channel::stop, 0);
    };
    verify(ex::finally);
    verify(ex::finally_always);
  };
  "C1 scheduling a cleanup and inline replay preserve the actual site"_test =
      [] {
        routing::worker first, last;
        auto a = first.loop.get_scheduler();
        auto b = last.loop.get_scheduler();
        auto verify = [&](auto source, auto target) {
          auto env = ex::prop{ex::get_start_scheduler, b};
          if constexpr (requires {
                          ex::get_completion_scheduler<value>(
                              ex::get_env(source), env);
                        })
            expect(ex::get_completion_scheduler<value>(ex::get_env(source),
                                                       env) == target);
          else
            expect(false);
          auto work =
              ex::let_value(std::move(source), routing::inspect_start{});
          if constexpr (ex::sender_in<decltype(work), decltype(env)>) {
            auto result = ex::sync_wait(ex::write_env(std::move(work), env));
            expect(result && std::get<0>(*result) == target);
          } else {
            expect(false);
          }
        };
        verify(ex::finally(ex::schedule(a), ex::schedule(b)), b);
        verify(ex::finally_always(ex::schedule(a), ex::just()), a);
        verify(ex::finally(ex::just(42), ex::just()), b);
        verify(ex::finally_always(ex::just(42), ex::just()), b);
      };
  "C1 inline primary preserves the parent at cleanup start"_test = [] {
    trace t;
    auto s = ex::finally(ex::just(42), work<step::cleanup, success>{
                                           &t, site::b, channel::success});
    published<value>(t, s, site::b);
    run(t, std::move(s), site::b, channel::success, 42);
    t.check(step::cleanup, phase::start, site::parent, site::parent);
  };
  "C3 failed capture takes the primary route unless cleanup is mandatory"_test =
      [] {
        check_finally<capture, success, error>(ex::finally, channel::capture,
                                               channel::success,
                                               channel::capture, -1, site::a);
        check_finally<capture, success, error>(
            ex::finally_always, channel::capture, channel::success,
            channel::capture, -1);
        check_finally<capture, failure, error>(
            ex::finally_always, channel::capture, channel::failure,
            channel::failure, 11);
      };
  "C4 release owns delivery and can replace a saved result"_test = [] {
    for (auto used : {channel::success, channel::failure, channel::stop})
      check_resource(channel::success, used, channel::success);
    check_resource(channel::success, channel::success, channel::failure);
    check_resource(channel::success, channel::success, channel::success,
                   site::b, site::parent);
  };
  "C5 only acquisition failures bypass both factories"_test = [] {
    for (auto acquired : {channel::failure, channel::stop}) {
      check_resource(acquired, channel::success, channel::success);
      check_resource<setup::normal, true>(acquired, channel::success,
                                          channel::success);
    }
  };
  "C5 acquire-only error inherits A and a competing release masks it"_test =
      [] {
        auto verify = []<bool OnlyAcquire>(channel status) {
          trace t;
          using Release =
              std::conditional_t<OnlyAcquire, success, release_result>;
          auto s = ex::with_resource(
              work<step::acquire, acquisition>{&t, site::a, status},
              [&](handle &) noexcept {
                return work<step::use, number>{&t, site::b, channel::success};
              },
              [&](handle &) noexcept {
                return work<step::release, Release>{
                    &t, site::c,
                    OnlyAcquire ? channel::success : channel::failure};
              });
          published<error>(t, s, OnlyAcquire ? site::a : site::absent);
          run(t, observe<error>(t, std::move(s)),
              status == channel::failure ? site::a : site::c, channel::success,
              17);
          expect(t.reads == 1);
          expect(t.inherited == (OnlyAcquire ? site::a : site::absent));
        };
        verify.template operator()<true>(channel::failure);
        verify.template operator()<false>(channel::failure);
        verify.template operator()<false>(channel::success);
      };
  "C6 setup failure starts release from acquire"_test = [] {
    for (auto release : {channel::success, channel::failure}) {
      check_resource<setup::factory>(channel::success, channel::success,
                                     release);
      check_resource<setup::connect>(channel::success, channel::success,
                                     release);
    }
  };
  "C7 release waits for use start, capture and retirement"_test = [] {
    for (auto where : {site::parent, site::b})
      for (bool hold : {false, true})
        check_resource(channel::success, channel::success, channel::success,
                       where, site::c, hold);
  };
}
