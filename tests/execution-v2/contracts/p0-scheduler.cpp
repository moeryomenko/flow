#include <boost/ut.hpp>
#include <concepts>
#include <flow/execution.hpp>
#include <thread>
#include <tuple>
#include <utility>

namespace {
namespace ex = flow::execution;
using namespace boost::ut;
using scheduler = decltype(std::declval<ex::run_loop &>().get_scheduler());

struct worker {
  ex::run_loop loop;
  std::jthread driver{[this] { loop.run(); }};

  ~worker() { loop.finish(); }
};

// Distinguish the query tags even though both schedulers have the same type.
struct attributes {
  scheduler value, error;
  auto query(ex::get_completion_scheduler_t<ex::set_value_t>) const noexcept {
    return value;
  }
  auto query(ex::get_completion_scheduler_t<ex::set_error_t>) const noexcept {
    return error;
  }
};

struct route : ex::forwarding_query_t {};
struct routed_attributes {
  scheduler value;
  auto query(ex::get_completion_scheduler_t<ex::set_value_t>) const noexcept {
    return value;
  }
  template <class E>
    requires requires(const E &e) { e.query(route{}); }
  auto query(ex::get_completion_scheduler_t<ex::set_error_t>,
             const E &e) const noexcept {
    return e.query(route{});
  }
};

template <class Attributes> struct source {
  using sender_concept = ex::sender_tag;
  Attributes env;
  scheduler delivery;
  bool second;
  Attributes get_env() const noexcept { return env; }

  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    return ex::completion_signatures<ex::set_value_t(int), ex::set_error_t(int),
                                     ex::set_error_t(long)>{};
  }

  template <class R> struct deliver {
    using receiver_concept = ex::receiver_tag;
    R r;
    bool second;

    void set_value() && noexcept {
      if (second)
        ex::set_error(std::move(r), 42L);
      else
        ex::set_error(std::move(r), 7);
    }
  };

  template <class R> auto connect(R r) && {
    // Delivery is independent of the query path used by let_error.
    return ex::connect(ex::schedule(delivery),
                       deliver<R>{std::move(r), second});
  }
};

auto recover(scheduler expected, std::thread::id thread, bool second) {
  return [=]<class Error>(Error &e) {
    const bool match =
        std::this_thread::get_id() == thread &&
        (second ? std::same_as<Error, long> : std::same_as<Error, int>);
    return ex::then(ex::read_env(ex::get_start_scheduler),
                    [=, v = int(e)](auto selected) noexcept {
                      return match && selected == expected &&
                                     std::this_thread::get_id() == thread
                                 ? v
                                 : -1;
                    });
  };
}
} // namespace

int main() {
  "let_error installs the error scheduler for both error types"_test = [] {
    worker a, b;
    auto first = a.loop.get_scheduler();
    auto second = b.loop.get_scheduler();
    expect(first != second);
    expect(a.driver.get_id() != b.driver.get_id());

    for (bool alt : {false, true}) {
      auto s = ex::let_error(source{attributes{first, second}, second, alt},
                             recover(second, b.driver.get_id(), alt));
      auto result = ex::sync_wait(std::move(s));
      expect(result && std::get<0>(*result) == (alt ? 42 : 7));
    }
  };

  "forwarded environment selects the error context before a second hop"_test =
      [] {
        worker a, b;
        for (bool reverse : {false, true}) {
          auto &target = reverse ? a : b;
          auto &other = reverse ? b : a;
          auto error = target.loop.get_scheduler();
          auto value = other.loop.get_scheduler();

          // The query is by channel. Both error types share the selected
          // resource.
          for (bool alt : {false, true}) {
            auto s = ex::let_error(source{routed_attributes{value}, error, alt},
                                   recover(error, target.driver.get_id(), alt));
            auto routed = ex::write_env(std::move(s), ex::prop{route{}, error});
            auto work =
                ex::then(ex::continues_on(std::move(routed), value),
                         [id = other.driver.get_id()](int v) noexcept {
                           return std::this_thread::get_id() == id ? v : -2;
                         });
            auto result = ex::sync_wait(std::move(work));
            expect(result && std::get<0>(*result) == (alt ? 42 : 7));
          }
        }
      };
}
