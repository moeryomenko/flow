#include <sched-flow/files.hpp>
#include <sched-flow/linux_uring/net.hpp>
#include <sched-flow/execution/runtime.hpp>
#include <utility>
#include <stop_token>

namespace ex = flow::execution;
namespace sf = sched_flow;

struct sink {
  using receiver_concept = ex::receiver_tag;
  int *count;
  std::stop_token token;
  auto get_env() const noexcept { return ex::prop(ex::get_stop_token, token); }
  void set_value(auto &&...) && noexcept { *count += 100; }
  void set_error(auto &&) && noexcept { ++*count; }
  void set_stopped() && noexcept { ++*count; }
};

template <class S>
concept exposes_signatures = requires { typename S::completion_signatures; };

template <class S> bool check(S source, std::stop_token token) {
  static_assert(ex::sender<S> && ex::sender_in<S, ex::env<>>);

  static_assert(!std::invocable<decltype(ex::connect), S &, sink>);

  static_assert(!exposes_signatures<S>);

  int count = 0;

  auto op = ex::connect(std::move(source) |
                            ex::then([](auto &&...) noexcept { return 1; }),
                        sink{&count, token});
  if (count)
    return false;

  ex::start(op);

  return count == 1;
}

using runtime = sf::runtime;
using transform = decltype(std::declval<runtime &>().transform_file({}));
using quiescence = decltype(std::declval<runtime &>().when_quiescent());
static_assert(!exposes_signatures<transform> &&
              !exposes_signatures<quiescence>);
static_assert(ex::sender_in<transform, ex::env<>>);
static_assert(ex::sender_in<quiescence, ex::env<>>);
static_assert(std::invocable<decltype(ex::connect), transform, sink>);
static_assert(std::invocable<decltype(ex::connect), quiescence, sink>);

int main() {
  std::stop_source stop;
  for (int i = 0; i < 2; ++i) {
    if (!check(sf::io::read_some_at(sf::io::file_handle{}, {}, 0),
               stop.get_token()) ||
        !check(sf::net::connect(sf::net::socket_handle{}, {}),
               stop.get_token()))
      return 1;

    stop.request_stop();
  }
}
