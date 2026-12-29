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
}
