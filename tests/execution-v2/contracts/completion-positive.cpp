#include "completion-fixture.hpp"

#include <boost/ut.hpp>

#include <memory>
#include <tuple>

namespace {
using namespace completion_fixture;
struct invalid {};
static_assert(
    !ex::sender_in<decltype(ex::then(ex::just(7), invalid{})), ex::env<>>);
static_assert(!ex::detail::sender_to<decltype(ex::just(7)), invalid>);

struct alternatives {
  using sender_concept = ex::sender_tag;
  template <class Self, class E>
  static consteval auto get_completion_signatures() {
    return ex::completion_signatures<value(int &), value(std::unique_ptr<int>),
                                     ex::set_stopped_t(),
                                     ex::set_error_t(long)>{};
  }
  template <class R> struct operation {
    using operation_state_concept = ex::operation_state_tag;
    R receiver;
    void start() & noexcept {
      int i = 4;
      ex::set_value(std::move(receiver), i);
    }
  };
  template <class R> auto connect(R r) const {
    return operation<R>{std::move(r)};
  }
};
struct mapper {
  int operator()(int &n) const noexcept { return ++n; }
  int operator()(std::unique_ptr<int> n) const noexcept { return *n; }
};
struct change : ex::default_domain {
  template <class E>
  static auto transform_sender(ex::start_t, alternatives, const E &) {
    return ex::just(std::make_unique<int>(11));
  }
};
} // namespace

int main() {
  using namespace boost::ut;
  "N6-N8 declared forwarding categories and transformed child"_test = [] {
    auto input = ex::then(alternatives{}, mapper{});
    auto a = ex::sync_wait(input);
    expect(a && std::get<0>(*a) == 5);
    auto b =
        ex::sync_wait(ex::write_env(input, ex::prop{ex::get_domain, change{}}));
    expect(b && std::get<0>(*b) == 11);
    auto c = ex::sync_wait(
        ex::upon_error(ex::just_error(4), [](int n) { return n; }));
    expect(c && std::get<0>(*c) == 4);
    auto d =
        ex::sync_wait(ex::upon_stopped(ex::just_stopped(), [] { return 9; }));
    expect(d && std::get<0>(*d) == 9);
    auto e = ex::sync_wait(
        ex::let_error(ex::just_error(5), [](int &v) { return ex::just(v); }));
    expect(e && std::get<0>(*e) == 5);
  };
}
