#include "route-fixture.hpp"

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
}
