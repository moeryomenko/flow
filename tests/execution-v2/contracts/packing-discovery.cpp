#include <boost/ut.hpp>
#include <concepts>
#include <exception>
#include <flow/execution.hpp>
#include <memory>
#include <tuple>
#include <utility>
#include <variant>

namespace {
namespace ex = flow::execution;
using namespace boost::ut;
using scheduler = decltype(std::declval<ex::run_loop &>().get_scheduler());
using parent =
    decltype(ex::prop{ex::get_start_scheduler, std::declval<scheduler>()});

struct needs_start {
  auto operator()(auto &...) const {
    return ex::read_env(ex::get_start_scheduler);
  }
};

struct token {};
struct migrate : ex::default_domain {
  template <class E>
  static auto transform_sender(ex::start_t, decltype(ex::just(token{})),
                               const E &e) {
    return ex::continues_on(ex::just(7), ex::get_scheduler(e));
  }
};

struct packet {
  packet() = default;
  packet(packet &&) noexcept = default;
  packet(const packet &) { throw 17; }
};

// Discovery only. Packing can throw on the value site or forward an
// exception_ptr from the error site. Neither site covers both paths.
struct split {
  using sender_concept = ex::sender_tag;
  scheduler a, b;
  auto get_env() const noexcept {
    return ex::env{ex::prop{ex::get_completion_scheduler<ex::set_value_t>, a},
                   ex::prop{ex::get_completion_scheduler<ex::set_error_t>, b}};
  }
  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    return ex::completion_signatures<ex::set_value_t(const packet &),
                                     ex::set_error_t(std::exception_ptr)>{};
  }
};

template <class S>
constexpr bool accepts_start =
    ex::sender_in<decltype(ex::let_error(std::declval<S>(), needs_start{})),
                  parent>;
} // namespace

int main() {
  "a start domain can turn just into a migrating replacement"_test = [] {
    using query_env =
        decltype(ex::env{ex::prop{ex::get_domain, migrate{}},
                         ex::prop{ex::get_scheduler, std::declval<scheduler>()},
                         std::declval<parent>()});
    auto l = ex::let_value(ex::just(), [] { return ex::just(token{}); });
    using observed = decltype(ex::let_value(l, needs_start{}));
    using converted = decltype(ex::transform_sender(
        ex::just(token{}), std::declval<const query_env &>()));
    using expected =
        decltype(ex::continues_on(ex::just(7), std::declval<scheduler>()));
    static_assert(std::same_as<converted, expected>);
    static_assert(ex::sender_in<decltype(l), query_env>);
    static_assert(ex::sender_in<observed, parent>);
    expect(!ex::sender_in<observed, query_env>);
  };

  "an explicit start repairs discovery after dynamic replacement"_test = [] {
    ex::run_loop loop;
    auto q = loop.get_scheduler();
    auto l = ex::let_value(ex::just(),
                           [q] { return ex::continues_on(ex::just(7), q); });
    using observed = decltype(ex::let_value(l, needs_start{}));
    auto local = ex::let_value(l, [q](int &v) {
      return ex::write_env(needs_start{}(v),
                           ex::prop{ex::get_start_scheduler, q});
    });
    static_assert(ex::sender_in<decltype(local), parent>);
    expect(!ex::sender_in<observed, parent>);
  };

  "exception_ptr from packing and passthrough has no single site"_test = [] {
    using variant = decltype(ex::into_variant(std::declval<split>()));
    using optional = decltype(ex::stopped_as_optional(std::declval<split>()));
    static_assert(ex::sender_in<variant, parent>);
    static_assert(ex::sender_in<optional, parent>);
    expect(!accepts_start<variant>);
    expect(!accepts_start<optional>);
  };

  "packing keeps move-only ownership"_test = [] {
    auto v =
        ex::sync_wait(ex::into_variant(ex::just(std::make_unique<int>(7))));
    auto o = ex::sync_wait(
        ex::stopped_as_optional(ex::just(std::make_unique<int>(42))));
    if (v && o && std::get<0>(*o)) {
      const auto &a = std::get<0>(std::get<0>(std::get<0>(*v)));
      const auto &b = *std::get<0>(*o);
      expect(a && *a == 7);
      expect(b && *b == 42);
    } else {
      expect(false);
    }
  };
}
