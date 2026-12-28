#include "trace-fixture.hpp"
#include <boost/ut.hpp>
#include <flow/detail/execution/nested-transform-expression.hpp>
#include <type_traits>
#include <utility>
using namespace boost::ut;
namespace d = flow::execution::detail;
namespace cases = domain_cases;

template <int N, class S, std::size_t... I>
auto exact(
    const typename S::seed &source, const typename S::environment &env,
    std::index_sequence<
        I...>) noexcept(noexcept(d::exact_transform_expression<N + 3>::
                                     call(d::transform_expression_steps<
                                              cases::completion_step<
                                                  S, static_cast<int>(I)>...,
                                              cases::start_step<S>,
                                              cases::start_step<S>>{},
                                          source, env))) {
  return d::exact_transform_expression<N + 3>::call(
      d::transform_expression_steps<
          cases::completion_step<S, static_cast<int>(I)>...,
          cases::start_step<S>, cases::start_step<S>>{},
      source, env);
}
template <int N, bool Throwing = false, bool Immovable = false>
void compare(int fail_call = -1, int fail_domain = -1) {
  using S = cases::scenario<N, Throwing, Immovable>;
  auto literal = cases::run(
      [](cases::trace &t) {
        (void)cases::literal_expression<N>::template call<S>(
            typename S::seed{&t}, typename S::environment{&t});
      },
      fail_call, fail_domain);
  auto actual = cases::run(
      [](cases::trace &t) {
        (void)exact<N, S>(typename S::seed{&t}, typename S::environment{&t},
                          std::make_index_sequence<N + 1>{});
      },
      fail_call, fail_domain);
  expect(eq(actual.moves, literal.moves));
  expect(actual.same_events(literal));
  expect(eq(actual.threw, literal.threw));
  expect(eq(actual.threw, fail_call >= 0 || fail_domain >= 0));
  for (auto live : actual.live)
    expect(eq(live, 0));
}
struct constexpr_tag {};
struct constexpr_domain {
  constexpr int transform_sender(constexpr_tag, int n,
                                 const int &) const noexcept {
    return n + 1;
  }
};
struct constexpr_step {
  using domain = constexpr_domain;
  using tag = constexpr_tag;
};
static_assert(d::exact_transform_expression<3>::call(
                  d::transform_expression_steps<constexpr_step, constexpr_step,
                                                constexpr_step>{},
                  39, 0) == 42);

struct reference_environment {
  int *value;
  int *calls;
};
struct lvalue_domain {
  int &transform_sender(constexpr_tag, int,
                        const reference_environment &env) const noexcept {
    ++*env.calls;
    return *env.value;
  }
};
struct lvalue_step {
  using domain = lvalue_domain;
  using tag = constexpr_tag;
};
struct preserve_lvalue {
  int &transform_sender(constexpr_tag, int &value,
                        const reference_environment &env) const noexcept {
    ++*env.calls;
    return value;
  }
  void transform_sender(constexpr_tag, int &&,
                        const reference_environment &) const = delete;
};
struct preserve_lvalue_step {
  using domain = preserve_lvalue;
  using tag = constexpr_tag;
};
struct xvalue_domain {
  int &&transform_sender(constexpr_tag, int,
                         const reference_environment &env) const noexcept {
    ++*env.calls;
    return std::move(*env.value);
  }
};
struct xvalue_step {
  using domain = xvalue_domain;
  using tag = constexpr_tag;
};
struct preserve_xvalue {
  int &&transform_sender(constexpr_tag, int &&value,
                         const reference_environment &env) const noexcept {
    ++*env.calls;
    return std::move(value);
  }
  void transform_sender(constexpr_tag, int &,
                        const reference_environment &) const = delete;
};
struct preserve_xvalue_step {
  using domain = preserve_xvalue;
  using tag = constexpr_tag;
};
struct explicit_domain {
  explicit_domain() = default;
  explicit_domain(const explicit_domain &) = delete;
  explicit_domain(explicit_domain &&) = delete;
  int transform_sender(this explicit_domain, constexpr_tag, int n,
                       const int &) noexcept {
    return n + 1;
  }
  void transform_sender() = delete;
};
struct explicit_step {
  using domain = explicit_domain;
  using tag = constexpr_tag;
};

int main() {
  "three generic consumers retain full expression"_test = [] { compare<4>(); };
  "short and maximum exact expression"_test = [] {
    compare<1>();
    compare<3>();
    compare<8>();
    compare<29>();
  };
  "immovable prvalues bind directly"_test = [] {
    compare<4, false, true>();
    compare<8, false, true>();
  };
  "call exceptions match literal unwinding"_test = [] {
    for (int i = 0; i <= 6; ++i)
      compare<4, true>(i);
  };
  "domain constructor exceptions match literal unwinding"_test = [] {
    for (int i = 0; i <= 5; ++i)
      compare<4, true>(-1, i);
    for (int i = 0; i <= 9; ++i)
      compare<8, true>(-1, i);
  };
  "control detects producer boundary move and early destruction"_test = [] {
    using S = cases::scenario<4>;
    auto reference = cases::run([](cases::trace &t) {
      (void)cases::literal_expression<4>::call<S>(S::seed{&t},
                                                  S::environment{&t});
    });
    // Deliberately segmented control, not a mock Flow implementation.
    // It demonstrates why a producer function is not a full-expression
    // substitute.
    auto segmented = cases::run([](cases::trace &t) {
      S::environment env{&t};
      auto producer = [&]() -> S::node<2> {
        return S::domain<1>().transform_sender(
            cases::value_tag(),
            S::domain<0>().transform_sender(cases::value_tag(), S::seed{&t},
                                            env),
            env);
      };
      auto bridge = [&](S::node<2> &&item) {
        return S::start_domain().transform_sender(
            cases::start_tag(),
            S::start_domain().transform_sender(
                cases::start_tag(),
                S::domain<4>().transform_sender(
                    cases::value_tag(),
                    S::domain<3>().transform_sender(
                        cases::value_tag(),
                        S::domain<2>().transform_sender(cases::value_tag(),
                                                        std::move(item), env),
                        env),
                    env),
                env),
            env);
      };
      (void)bridge(producer());
    });
    expect(segmented.moves > reference.moves);
    expect(!segmented.same_events(reference));
    auto observation = [](const cases::trace &t) {
      for (int i = 0; i != t.used; ++i)
        if (t.events[static_cast<std::size_t>(i)].type == cases::kind::observed)
          return t.events[static_cast<std::size_t>(i)].id;
      return -1;
    };
    // Destruction of function parameters is implementation-defined in timing;
    // compare relative observations rather than imposing GCC's choice on Clang.
    expect(observation(segmented) <= observation(reference));
  };
  "lvalue and xvalue categories survive overloaded consumers"_test = [] {
    int n = 42, calls = 0, input = 0;
    reference_environment env{&n, &calls};
    using L = d::transform_expression_steps<lvalue_step, preserve_lvalue_step>;
    using X = d::transform_expression_steps<xvalue_step, preserve_xvalue_step>;
    static_assert(std::same_as<decltype(d::exact_transform_expression<2>::call(
                                   L{}, 0, env)),
                               int &>);
    static_assert(std::same_as<decltype(d::exact_transform_expression<2>::call(
                                   X{}, 0, env)),
                               int &&>);
    int &left = d::exact_transform_expression<2>::call(L{}, input, env);
    int &&right = d::exact_transform_expression<2>::call(X{}, input, env);
    expect(&left == &n && &right == &n);
    expect(eq(calls, 4));
  };
  "overloaded explicit object parameter receives domain prvalue"_test = [] {
    auto result = d::exact_transform_expression<2>::call(
        d::transform_expression_steps<explicit_step, explicit_step>{}, 40, 0);
    expect(eq(result, 42));
  };
  "noexcept matches exact expression"_test = [] {
    using S = cases::scenario<4>;
    using T = cases::scenario<4, true>;
    static_assert(noexcept(exact<4, S>(std::declval<const S::seed &>(),
                                       std::declval<const S::environment &>(),
                                       std::make_index_sequence<5>{})));
    static_assert(!noexcept(exact<4, T>(std::declval<const T::seed &>(),
                                        std::declval<const T::environment &>(),
                                        std::make_index_sequence<5>{})));
    expect(true);
  };
}
