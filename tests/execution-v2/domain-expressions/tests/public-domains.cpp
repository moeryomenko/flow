#define FLOW_DOMAIN_PUBLIC 1
#include "trace-fixture.hpp"
#include <boost/ut.hpp>
#include <concepts>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

using namespace boost::ut;
namespace cases = domain_cases;
namespace ex = flow::execution;

template <int N, bool Throwing = false, bool Immovable = false>
void compare_public(int fail_call = -1) {
  using S = cases::scenario<N, Throwing, Immovable>;
  static_assert(
      std::same_as<decltype(ex::transform_sender(
                       std::declval<typename S::seed>(),
                       std::declval<const typename S::environment &>())),
                   typename S::finished>);
  static_assert(noexcept(ex::transform_sender(
                    std::declval<typename S::seed>(),
                    std::declval<const typename S::environment &>())) ==
                !Throwing);
  auto literal = cases::run(
      [](cases::trace &t) {
        (void)cases::literal_expression<N>::template call<S>(
            typename S::seed{&t}, typename S::environment{&t});
      },
      fail_call);
  auto actual = cases::run(
      [](cases::trace &t) {
        (void)ex::transform_sender(typename S::seed{&t},
                                   typename S::environment{&t});
      },
      fail_call);
  expect(eq(actual.moves, literal.moves));
  expect(actual.same_events(literal));
  expect(eq(actual.threw, literal.threw));
  expect(eq(actual.threw, fail_call >= 0));
  for (auto live : actual.live)
    expect(eq(live, 0));
}

void save_trace(const std::filesystem::path &path, const cases::trace &trace) {
  std::ofstream out(path);
  if (!out)
    throw std::runtime_error("cannot create trace artifact");
  out << "{\n  \"moves\": " << trace.moves
      << ",\n  \"threw\": " << (trace.threw ? "true" : "false")
      << ",\n  \"events\": [";
  for (int i = 0; i != trace.used; ++i) {
    const auto &event = trace.events[static_cast<std::size_t>(i)];
    if (i)
      out << ',';
    out << "\n    {\"kind\":" << static_cast<int>(event.type)
        << ",\"stage\":" << event.stage << ",\"id\":" << event.id << '}';
  }
  out << "\n  ]\n}\n";
  out.close();
  if (!out)
    throw std::runtime_error("trace artifact write failed");
}

template <int N, bool Throwing = false> int report_long(int fail_call = -1) {
  using S = cases::scenario<N, Throwing>;
  auto reference = cases::run(
      [](cases::trace &t) {
        (void)cases::literal_expression<N>::template call<S>(
            typename S::seed{&t}, typename S::environment{&t});
      },
      fail_call);
  auto actual = cases::run(
      [](cases::trace &t) {
        (void)ex::transform_sender(typename S::seed{&t},
                                   typename S::environment{&t});
      },
      fail_call);
  bool equal = actual.same_events(reference);
  bool balanced = true;
  for (auto live : actual.live)
    balanced = balanced && live == 0;
  bool expected_throw = fail_call >= 0;
  std::printf("long-chain transitions=%d evaluation_calls=%d literal_moves=%d "
              "actual_moves=%d events_equal=%s balanced=%s\n",
              N, N + 3, reference.moves, actual.moves, equal ? "true" : "false",
              balanced ? "true" : "false");
  if (const char *directory = std::getenv("FLOW_DOMAIN_TRACE_DIR")) {
    std::filesystem::path root(directory);
    std::filesystem::create_directories(root);
    auto stem = std::string("calls-") + std::to_string(N + 3) +
                (Throwing ? "-unwind" : "-normal");
    save_trace(root / (stem + "-literal.json"), reference);
    save_trace(root / (stem + "-actual.json"), actual);
  }
  return equal && balanced && reference.threw == expected_throw &&
                 actual.threw == expected_throw
             ? EXIT_SUCCESS
             : EXIT_FAILURE;
}

// Record constructor argument lifetimes separately from by-value parameters.
// All intermediates bind to references. No move can mask an expired guard.
struct guarded_chain {
  static inline int live = 0;
  struct guard {
    guard() noexcept { ++live; }
    ~guard() { --live; }
  };
  struct start_domain;
  struct environment {
    start_domain query(ex::get_domain_t) const noexcept;
  };
  template <int I> struct domain;
  template <int I> struct node {
    using sender_concept = ex::sender_tag;
    auto get_env() const noexcept { return cases::attributes<domain<I>>{}; }
  };
  using seed = node<0>;
  template <int I> struct domain {
    domain(const guard & = {}) noexcept {}
    domain(domain &&) = delete;
    node<(I < 33 ? I + 1 : I)>
    transform_sender(ex::set_value_t, const node<I> &,
                     const environment &) const noexcept {
      return {};
    }
  };
  struct start_domain {
    start_domain(const guard & = {}) noexcept {}
    start_domain(start_domain &&) = delete;
    int transform_sender(ex::start_t, const node<33> &,
                         const environment &) const noexcept {
      return live;
    }
    int transform_sender(ex::start_t, int result,
                         const environment &) const noexcept {
      return result;
    }
  };
};

inline guarded_chain::start_domain
guarded_chain::environment::query(ex::get_domain_t) const noexcept {
  return {};
}

int main(int argc, char **argv) {
  // Residuals are real failures, never WILL_FAIL or ignored exit codes.
  if (argc == 2) {
    std::string_view argument(argv[1]);
    if (argument == "--long-chain=30")
      return report_long<30>();
    if (argument == "--long-chain" || argument == "--long-chain=33")
      return report_long<33>();
    if (argument == "--long-chain=64")
      return report_long<64>();
    if (argument == "--long-unwind=33")
      return report_long<33, true>(31);
    std::fprintf(stderr, "unknown argument\n");
    return EXIT_FAILURE;
  }
  if (argc != 1)
    return EXIT_FAILURE;
  "public CPO three by-value templates and lifetime"_test = [] {
    compare_public<4>();
  };
  "public CPO short and exact-path boundary"_test = [] {
    compare_public<1>();
    compare_public<3>();
    compare_public<8>();
    compare_public<29>();
  };
  "public CPO immovable class prvalues"_test = [] {
    compare_public<4, false, true>();
    compare_public<33, false, true>();
  };
  "public CPO call exceptions and unwinding"_test = [] {
    for (int i = 0; i <= 6; ++i)
      compare_public<4, true>(i);

    for (int i : {30, 31, 32, 33, 34, 35})
      compare_public<33, true>(i);
  };
  "constructor arguments survive across expression boundaries"_test = [] {
    using S = guarded_chain;
    const S::environment env{};
    const auto literal = cases::literal_expression<33>::call<S>(S::seed{}, env);
    expect(eq(S::live, 0));
    const auto actual = ex::transform_sender(S::seed{}, env);
    expect(eq(S::live, 0));
    expect(eq(literal, 36));
    expect(eq(actual, literal));
  };
}
