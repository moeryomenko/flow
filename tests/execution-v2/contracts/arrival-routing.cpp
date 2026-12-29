#include "route-fixture.hpp"

using namespace routing;
using namespace boost::ut;

namespace {
struct record {
  int calls = 0;
  observation result{};
};

struct sink {
  using receiver_concept = ex::receiver_tag;
  scheduler q;
  ex::inplace_stop_token token;
  record *out;
  auto get_env() const noexcept {
    return ex::env{ex::prop{ex::get_start_scheduler, q},
                   ex::prop{ex::get_scheduler, q},
                   ex::prop{ex::get_stop_token, token}, ex::prop{marker{}, 73}};
  }
  void set_value(observation value) && noexcept {
    ++out->calls;
    out->result = value;
  }
  void set_stopped() && noexcept { std::terminate(); }
  void set_error(auto &&) && noexcept { std::terminate(); }
};

// Completion occurs inside fan_state::request_stop. Its low bit keeps
// the last child's arrival from finishing until the callback releases it.
struct stop_only {
  using sender_concept = ex::sender_tag;
  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    return ex::completion_signatures<ex::set_stopped_t()>{};
  }
  template <class R> struct op {
    using operation_state_concept = ex::operation_state_tag;
    R r;
    struct notify {
      R *target;
      void operator()() const noexcept { ex::set_stopped(std::move(*target)); }
    };
    std::optional<ex::inplace_stop_callback<notify>> cb;
    void start() & noexcept {
      cb.emplace(ex::get_stop_token(ex::get_env(r)), notify{&r});
    }
  };
  template <class R> auto connect(R r) && { return op<R>{std::move(r), {}}; }
};

void verify(const record &out, std::thread::id thread) {
  expect(out.calls == 1);
  expect(out.result.thread == thread);
  expect(!out.result.start);
  expect(out.result.has_scheduler && out.result.property == 73);
}
} // namespace

int main() {
  "external stop callback owns the last arrival"_test = [] {
    ex::run_loop parent;
    ex::inplace_stop_source source;
    record out;
    auto s = ex::let_stopped(ex::when_all(stop_only{}),
                             [] { return ex::read_env(probe{}); });
    auto op = ex::connect(
        std::move(s), sink{parent.get_scheduler(), source.get_token(), &out});
    ex::start(op);
    expect(out.calls == 0);
    std::jthread driver([&] { source.request_stop(); });
    auto id = driver.get_id();
    driver.join();
    verify(out, id);
  };

  "child arrives after the startup frame has returned"_test = [] {
    ex::run_loop parent, loop;
    ex::inplace_stop_source source;
    record out;
    auto j = ex::when_all(ex::just(), ex::schedule(loop.get_scheduler()));
    auto s = ex::let_value(std::move(j), [] { return ex::read_env(probe{}); });
    auto op = ex::connect(
        std::move(s), sink{parent.get_scheduler(), source.get_token(), &out});
    ex::start(op);
    expect(out.calls == 0);
    std::jthread driver([&] { loop.run(); });
    auto id = driver.get_id();
    loop.finish();
    driver.join();
    verify(out, id);
  };

  "startup can own the last arrival with a stoppable parent"_test = [] {
    ex::run_loop parent;
    ex::inplace_stop_source source;
    record out;
    auto s = ex::let_value(ex::when_all(ex::just(), ex::just()),
                           [] { return ex::read_env(probe{}); });
    auto op = ex::connect(
        std::move(s), sink{parent.get_scheduler(), source.get_token(), &out});
    ex::start(op);
    verify(out, std::this_thread::get_id());
  };
}
