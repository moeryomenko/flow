#include "route-fixture.hpp"

#include <execution>
#include <memory>
#include <stdexcept>

using namespace routing;
using namespace boost::ut;

namespace {
struct throwing_move {
  std::thread::id destination;
  explicit throwing_move(std::thread::id id) : destination(id) {}
  throwing_move(throwing_move &&other) : destination(other.destination) {
    if (std::this_thread::get_id() == destination)
      throw std::runtime_error("stop conversion");
  }
};

struct step {
  template <class T> void operator()(int, T &) const noexcept {}
  template <class T> void operator()(int, int, T &) const noexcept {}
};

template <class Bulk> void exercise(Bulk bulk) {
  both([&](branch s, worker &target, worker &) {
    check(bulk(recover(s), ex::seq, 2, step{}), target, true);
    auto c = bulk(collision(s), ex::seq, 1, step{});
    expect(!reads_start<decltype(c)>);
    check(std::move(c), target, false);
    auto dynamic = ex::let_value(ex::just(), [q = target.loop.get_scheduler()] {
      return ex::continues_on(ex::just(7), q);
    });
    check(bulk(std::move(dynamic), ex::seq, 0, step{}), target, false);
  });
}
} // namespace

int main() {
  "stopped_as_error preserves exact and conflicting values"_test = [] {
    both([](branch s, worker &target, worker &) {
      check(ex::stopped_as_error(recover(s), 55), target, true);
      check(ex::stopped_as_error(collision(s), 55), target, false);
      auto l = ex::let_value(ex::just(), [s] { return collision(s); });
      check(ex::stopped_as_error(std::move(l), 55), target, false);
    });
  };

  "converted stop runs on the stop resource"_test = [] {
    worker a, b;
    source<true> s{{a.loop.get_scheduler(), b.loop.get_scheduler()}, true};
    auto mapped = ex::then(ex::stopped_as_error(s, 55),
                           [](int) noexcept { return false; });
    auto work = ex::let_error(std::move(mapped), [&](auto &error) {
      bool payload = false;
      if constexpr (std::same_as<decltype(error), int &>)
        payload = error == 55;
      return ex::then(ex::read_env(probe{}), [&, payload](observation o) {
        return payload && o.thread == b.driver.get_id() &&
               o.start == b.loop.get_scheduler();
      });
    });
    auto r = ex::sync_wait(std::move(work));
    expect(r && std::get<0>(*r));
  };

  "direct and converted exceptions collide on distinct workers"_test = [] {
    worker a, b;
    for (bool stop : {false, true}) {
      source<true> input{{a.loop.get_scheduler(), b.loop.get_scheduler()},
                         stop};
      auto child = ex::then(input, [](int) -> observation {
        throw std::runtime_error("direct");
      });
      auto converted = ex::stopped_as_error(
          std::move(child),
          std::make_exception_ptr(std::runtime_error("stop")));
      auto result = ex::sync_wait(
          ex::let_error(std::move(converted), [](std::exception_ptr &) {
            return ex::read_env(probe{});
          }));
      expect(result && !std::get<0>(*result).start &&
             std::get<0>(*result).thread == (stop ? b : a).driver.get_id());
    }
  };

  "move-only conversion and its setup error use the stop site"_test = [] {
    worker a, b;
    source<true> input{{a.loop.get_scheduler(), b.loop.get_scheduler()}, true};
    auto verify = [&](auto error) {
      auto converted = ex::stopped_as_error(input, std::move(error));
      auto mapped =
          ex::then(std::move(converted), [](int) noexcept { return false; });
      auto result = ex::sync_wait(ex::let_error(std::move(mapped), [&](auto
                                                                           &e) {
        bool payload = false;
        if constexpr (std::same_as<decltype(e), std::unique_ptr<int> &>)
          payload = e && *e == 55;
        else if constexpr (std::same_as<decltype(e), std::exception_ptr &>) {
          try {
            std::rethrow_exception(e);
          } catch (const std::runtime_error &) {
            payload = std::same_as<decltype(error), throwing_move>;
          }
        }
        return ex::then(ex::read_env(probe{}), [&, payload](observation o) {
          return payload && o.thread == b.driver.get_id() &&
                 o.start == b.loop.get_scheduler();
        });
      }));
      expect(result && std::get<0>(*result));
    };
    verify(std::make_unique<int>(55));
    verify(throwing_move{b.driver.get_id()});
  };

  "indexed bulk follows each reachable input"_test = [] { exercise(ex::bulk); };
  "chunked bulk follows each reachable input"_test = [] {
    exercise(ex::bulk_chunked);
  };
  "unchunked bulk follows each reachable input"_test = [] {
    exercise(ex::bulk_unchunked);
  };

  "partitioned bulk keeps only its guaranteed value site"_test = [] {
    auto verify = [](const auto &resource) {
      auto work =
          ex::bulk(ex::schedule(resource), ex::par, 8, [](int) noexcept {});
      auto value = ex::let_value(std::move(work), [] {
        return ex::read_env(ex::get_start_scheduler);
      });
      auto result = ex::sync_wait(std::move(value));
      expect(result && std::get<0>(*result) == resource);

      auto failed =
          ex::bulk_unchunked(ex::schedule(resource), ex::par, 8, [](int i) {
            if (i == 3)
              throw std::runtime_error("partition");
          });
      auto mapped =
          ex::then(std::move(failed), []() noexcept { return false; });
      auto error = ex::let_error(std::move(mapped), [](std::exception_ptr &e) {
        return ex::read_env([present = bool(e)](const auto &env) noexcept {
          return present && !requires { ex::get_start_scheduler(env); };
        });
      });
      auto observed = ex::sync_wait(std::move(error));
      expect(observed && std::get<0>(*observed));
    };
    verify(ex::get_parallel_scheduler());
    verify(ex::task_scheduler{ex::inline_scheduler{}});
  };

  "bulk exception follows its only throwing input"_test = [] {
    worker a, b;
    branch s{{a.loop.get_scheduler(), b.loop.get_scheduler()}, false};
    auto work = ex::bulk_unchunked(
        recover(s), ex::seq, 1,
        []<class T>(int, T &) noexcept(std::same_as<T, long>) {
          if constexpr (std::same_as<T, int>)
            throw std::runtime_error("bulk");
        });
    auto mapped =
        ex::then(std::move(work), [](auto) noexcept { return false; });
    auto result = ex::let_error(std::move(mapped), [&](std::exception_ptr &) {
      return ex::then(ex::read_env(probe{}), [&](observation o) noexcept {
        return o.thread == a.driver.get_id() &&
               o.start == a.loop.get_scheduler();
      });
    });
    auto r = ex::sync_wait(std::move(result));
    expect(r && std::get<0>(*r));
  };
}
