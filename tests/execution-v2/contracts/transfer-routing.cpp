#include <boost/ut.hpp>
#include <concepts>
#include <exception>
#include <flow/execution.hpp>
#include <memory>
#include <thread>
#include <tuple>
#include <utility>

namespace {
namespace ex = flow::execution;
using namespace boost::ut;

struct worker {
  ex::run_loop loop;
  std::jthread driver{[this] { loop.run(); }};
  ~worker() { loop.finish(); }
};

using scheduler = decltype(std::declval<ex::run_loop &>().get_scheduler());

template <bool Stop> struct dispatch {
  using sender_concept = ex::sender_tag;
  scheduler target;
  bool reject;
  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    if constexpr (Stop)
      return ex::completion_signatures<ex::set_value_t(),
                                       ex::set_stopped_t()>{};
    else
      return ex::completion_signatures<ex::set_value_t(),
                                       ex::set_error_t(long)>{};
  }
  template <class R> struct signal {
    using receiver_concept = ex::receiver_tag;
    R r;
    bool reject;
    void set_value() && noexcept {
      if (!reject)
        ex::set_value(std::move(r));
      else if constexpr (Stop)
        ex::set_stopped(std::move(r));
      else
        ex::set_error(std::move(r), 42L);
    }
  };
  template <class R> auto connect(R r) && {
    return ex::connect(ex::schedule(target), signal<R>{std::move(r), reject});
  }
};

template <bool Stop = false> struct split_scheduler {
  using scheduler_concept = ex::scheduler_tag;
  scheduler value, error;
  bool reject;
  bool operator==(const split_scheduler &) const = default;
  auto schedule() const noexcept {
    return dispatch<Stop>{reject ? error : value, reject};
  }
  auto query(ex::get_forward_progress_guarantee_t) const noexcept {
    return ex::forward_progress_guarantee::weakly_parallel;
  }
  auto query(ex::get_completion_scheduler_t<ex::set_value_t>) const noexcept {
    return value;
  }
  auto query(ex::get_completion_scheduler_t<ex::set_stopped_t>) const noexcept
    requires Stop
  {
    return error;
  }
  auto query(ex::get_completion_scheduler_t<ex::set_error_t>) const noexcept {
    return error;
  }
};

template <class S, class T>
concept error_route = requires(const S &s) {
  ex::get_env(s).query(ex::signature_scheduler_t<ex::set_error_t(T)>{},
                       ex::env<>{});
};

struct has_start {
  std::thread::id expected;
  template <class E> auto operator()(const E &e) const noexcept {
    return std::pair{std::this_thread::get_id() == expected,
                     requires { ex::get_start_scheduler(e); }};
  }
};

struct marker : ex::forwarding_query_t {
  template <class E> int operator()(const E &e) const noexcept {
    return e.query(*this);
  }
};

struct throwing_packet {
  throwing_packet() = default;
  throwing_packet(const throwing_packet &) { throw 42; }
};

struct capture_receiver {
  using receiver_concept = ex::receiver_tag;
  int &calls;
  int &result;
  void set_value(throwing_packet &&) && noexcept { ++calls; }
  void set_error(std::exception_ptr error) && noexcept {
    ++calls;
    try {
      std::rethrow_exception(error);
    } catch (int value) {
      result = value;
    } catch (...) {
      result = -1;
    }
  }
};
} // namespace

int main() {
  "connect is lazy and capture failure replays exactly once"_test = [] {
    throwing_packet packet;
    int started = 0, calls = 0, result = 0;
    auto source =
        ex::then(ex::just(), [&]() noexcept -> const throwing_packet & {
          ++started;
          return packet;
        });
    auto op =
        ex::connect(ex::continues_on(std::move(source), ex::inline_scheduler{}),
                    capture_receiver{calls, result});
    expect(started == 0 && calls == 0);
    ex::start(op);
    expect(started == 1 && calls == 1 && result == 42);
  };

  "transfer exposes the receiver environment while connecting let_error"_test =
      [] {
        worker w;
        auto inner = ex::let_error(ex::just_error(7), [](int &e) {
          return ex::then(ex::read_env(marker{}),
                          [v = e](int x) noexcept { return v + x; });
        });
        auto source = ex::write_env(std::move(inner), ex::prop{marker{}, 35});
        auto s = ex::then(
            ex::continues_on(std::move(source), w.loop.get_scheduler()),
            [id = w.driver.get_id()](int v) noexcept {
              return std::this_thread::get_id() == id ? v : -1;
            });
        auto r = ex::sync_wait(std::move(s));
        expect(r && std::get<0>(*r) == 42);
      };

  "transfer delivers move-only value, error and stopped on target"_test = [] {
    worker w;
    auto target = w.loop.get_scheduler();
    auto success = [id = w.driver.get_id()]() noexcept {
      return std::this_thread::get_id() == id;
    };
    auto v =
        ex::then(ex::continues_on(ex::just(std::make_unique<int>(42)), target),
                 [=](std::unique_ptr<int> p) noexcept {
                   return success() && p && *p == 42;
                 });
    auto e = ex::upon_error(ex::continues_on(ex::just_error(7), target),
                            [=](auto err) noexcept {
                              if constexpr (std::same_as<decltype(err), int>)
                                return success() && err == 7;
                              else
                                return false;
                            });
    auto s =
        ex::upon_stopped(ex::continues_on(ex::just_stopped(), target), success);
    auto verify = [](auto work) {
      auto r = ex::sync_wait(std::move(work));
      expect(r && std::get<0>(*r));
    };
    verify(std::move(v));
    verify(std::move(e));
    verify(std::move(s));
  };

  "captured error and rejection select different resources"_test = [] {
    worker a, b;
    for (bool reject : {false, true}) {
      split_scheduler sch{a.loop.get_scheduler(), b.loop.get_scheduler(),
                          reject};
      auto child = ex::continues_on(ex::just_error(7), sch);
      static_assert(error_route<decltype(child), int>);
      static_assert(error_route<decltype(child), long>);
      static_assert(!error_route<decltype(child), float>);
      auto &target = reject ? b : a;
      auto expected = target.loop.get_scheduler();
      auto id = target.driver.get_id();
      auto s = ex::let_error(std::move(child), [=]<class E>(E &e) {
        const bool right = reject == std::same_as<E, long> &&
                           e == (reject ? 42 : 7) &&
                           std::this_thread::get_id() == id;
        return ex::then(ex::read_env(ex::get_start_scheduler),
                        [=](auto selected) noexcept {
                          return right && selected == expected;
                        });
      });
      auto r = ex::sync_wait(std::move(s));
      expect(r && std::get<0>(*r));

      auto collision = ex::continues_on(ex::just_error(7L), sch);
      static_assert(!error_route<decltype(collision), long>);
      auto observed = ex::let_error(std::move(collision), [id](long &) {
        return ex::read_env(has_start{id});
      });
      auto result = ex::sync_wait(std::move(observed));
      expect(result && std::get<0>(*result).first &&
             !std::get<0>(*result).second);
    }
  };

  "captured stop and schedule stop conflict on different drivers"_test = [] {
    worker a, b;
    for (bool reject : {false, true}) {
      split_scheduler<true> sch{a.loop.get_scheduler(), b.loop.get_scheduler(),
                                reject};
      auto child = ex::continues_on(ex::just_stopped(), sch);
      auto id = (reject ? b : a).driver.get_id();
      auto work = ex::let_stopped(std::move(child),
                                  [id] { return ex::read_env(has_start{id}); });
      auto r = ex::sync_wait(std::move(work));
      expect(r && std::get<0>(*r).first && !std::get<0>(*r).second);
    }
  };

  "schedule stop alone inherits its explicit resource"_test = [] {
    worker a, b;
    split_scheduler<true> sch{a.loop.get_scheduler(), b.loop.get_scheduler(),
                              true};
    auto child = ex::continues_on(ex::just(false), sch);
    auto work = ex::let_stopped(std::move(child), [&] {
      return ex::then(ex::read_env(ex::get_start_scheduler),
                      [&](auto q) noexcept {
                        return q == sch.error &&
                               std::this_thread::get_id() == b.driver.get_id();
                      });
    });
    auto r = ex::sync_wait(std::move(work));
    expect(r && std::get<0>(*r));
  };

  "starts_on separates rejection from the child error"_test = [] {
    worker a, b;
    for (bool reject : {false, true}) {
      split_scheduler<> sch{a.loop.get_scheduler(), b.loop.get_scheduler(),
                            reject};
      auto child = ex::starts_on(sch, ex::just_error(7L));
      auto id = (reject ? b : a).driver.get_id();
      auto work = ex::let_error(std::move(child), [id](auto &) {
        return ex::read_env(has_start{id});
      });
      auto r = ex::sync_wait(std::move(work));
      expect(r && std::get<0>(*r).first && !std::get<0>(*r).second);
    }
    split_scheduler<> sch{a.loop.get_scheduler(), b.loop.get_scheduler(), true};
    auto child = ex::starts_on(sch, ex::just_error(7));
    // The rejection and child error have distinct signatures and sites.
    using Query = decltype(ex::get_completion_scheduler<ex::set_error_t>);
    using Attributes = decltype(ex::get_env(child));
    static_assert(!std::invocable<Query, Attributes, ex::env<>>);

    auto work = ex::let_error(std::move(child), [&](auto &error) {
      return ex::then(ex::read_env(ex::get_start_scheduler),
                      [&, rejected = std::same_as<decltype(error), long &>](
                          auto q) noexcept {
                        return rejected && q == sch.error &&
                               std::this_thread::get_id() == b.driver.get_id();
                      });
    });
    auto r = ex::sync_wait(std::move(work));
    expect(r && std::get<0>(*r));
  };

  "capture exception follows successful dispatch"_test = [] {
    worker a, b;
    throwing_packet packet;
    split_scheduler<> sch{a.loop.get_scheduler(), b.loop.get_scheduler(),
                          false};
    auto child =
        ex::then(ex::just(),
                 [&]() noexcept -> const throwing_packet & { return packet; });
    auto replay = ex::continues_on(std::move(child), sch);
    auto result = ex::then(std::move(replay),
                           [](throwing_packet &&) noexcept { return false; });
    auto work = ex::let_error(std::move(result), [&]<class E>(E &) {
      return ex::then(
          ex::read_env(ex::get_start_scheduler), [&](auto q) noexcept {
            return std::same_as<E, std::exception_ptr> && q == sch.value &&
                   std::this_thread::get_id() == a.driver.get_id();
          });
    });
    auto r = ex::sync_wait(std::move(work));
    expect(r && std::get<0>(*r));
  };
}
