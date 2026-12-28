#include "../adapters/flow.hpp"
#include <boost/ut.hpp>
#include <concepts>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <oracles/cases.hpp>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>

namespace common_oracles {
#include <oracles/literal.inc>
}
namespace o = common_oracles;
using P = oracle_provider::api;
#if ORACLE_CASE == 0
using C = o::identity<P>;
inline constexpr const char *case_name = "identity";
#elif ORACLE_CASE == 1
using C = o::chain<P, 1>;
inline constexpr const char *case_name = "short";
#elif ORACLE_CASE == 2
using C = o::chain<P, 4>;
inline constexpr const char *case_name = "moves";
#elif ORACLE_CASE == 3
using C = o::chain<P, 30>;
inline constexpr const char *case_name = "calls33";
#elif ORACLE_CASE == 4
using C = o::chain<P, 33>;
inline constexpr const char *case_name = "calls36";
#elif ORACLE_CASE == 5
using C = o::chain<P, 64>;
inline constexpr const char *case_name = "calls67";
#elif ORACLE_CASE == 6
using C = o::chain<P, 4, false, true>;
inline constexpr const char *case_name = "immovable";
#elif ORACLE_CASE == 7
using C = o::chain<P, 4, false, false, false, true>;
inline constexpr const char *case_name = "const_prvalue";
#elif ORACLE_CASE == 8
using C = o::chain<P, 4, false, false, false, false, true>;
inline constexpr const char *case_name = "noexcept_move";
#elif ORACLE_CASE == 9
using C = o::chain<P, 4, false, false, true>;
inline constexpr const char *case_name = "borrow";
#elif ORACLE_CASE == 10
using C = o::chain<P, 4, false, false, false, false, false, true>;
inline constexpr const char *case_name = "default_guards";
#elif ORACLE_CASE == 11
using C = o::chain<P, 4, true>;
inline constexpr const char *case_name = "call_unwind";
#elif ORACLE_CASE == 12
using C = o::chain<P, 4, false, false, false, false, false, true, true>;
inline constexpr const char *case_name = "argument_unwind";
#else
#error "Invalid ORACLE_CASE"
#endif
inline constexpr int fail_call = ORACLE_CASE == 11 ? 2 : -1;
inline constexpr int fail_domain = -1;
inline constexpr int fail_guard = ORACLE_CASE == 12 ? 2002 : -1;

// The identity literal simply returns the same lvalue. Every other case uses
// an independent nested expression.
template <class Case>
decltype(auto) literal(typename Case::seed &source,
                       const typename Case::environment &env) noexcept([] {
  if constexpr (Case::transitions == 0)
    return true;
  else
    return noexcept(o::literal_calls<Case::transitions>::template call<Case>(
        std::declval<typename Case::seed &>(),
        std::declval<const typename Case::environment &>()));
}()) {
  if constexpr (Case::transitions == 0)
    return (source);
  else
    return o::literal_calls<Case::transitions>::template call<Case>(source,
                                                                    env);
}
template <class Case>
typename Case::environment make_environment(o::trace &state) {
  if constexpr (Case::transitions == 0)
    return typename Case::environment{};
  else
    return {&state};
}

void write_trace(std::ostream &out, const o::trace &t) {
  out << "{\"moves\":" << t.moves << ",\"copies\":" << t.copies
      << ",\"threw\":" << (t.threw ? "true" : "false")
      << ",\"balanced\":" << (t.balanced() ? "true" : "false")
      << ",\"events\":[";
  for (int i = 0; i != t.used; ++i) {
    if (i)
      out << ',';
    const auto &e = t.events[static_cast<std::size_t>(i)];
    out << '[' << static_cast<int>(e.kind) << ',' << e.stage << ',' << e.id
        << ']';
  }
  out << "]}";
}
struct report {
  o::trace reference;
  o::trace actual;
  bool supported = false;
  bool actual_executed = false;
  bool actual_execution_started = false;
  bool literal_noexcept = false;
  bool actual_noexcept = false;
  bool same_type = false;
  bool match = false;
  void save(const char *path) const {
    std::ofstream out(path);
    if (!out)
      throw std::runtime_error("cannot create oracle report");
    out << "{\"schema\":1,\"library\":\"" << oracle_provider::name
        << "\",\"case\":\"" << case_name
        << "\",\"calls\":" << C::evaluation_calls
        << ",\"supported\":" << (supported ? "true" : "false")
        << ",\"actual_executed\":" << (actual_executed ? "true" : "false")
        << ",\"actual_execution_started\":"
        << (actual_execution_started ? "true" : "false")
        << ",\"literal_noexcept\":" << (literal_noexcept ? "true" : "false")
        << ",\"actual_noexcept\":";
    if (supported)
      out << (actual_noexcept ? "true" : "false");
    else
      out << "null";
    out << ",\"same_type\":" << (same_type ? "true" : "false")
        << ",\"match\":" << (match ? "true" : "false") << ",\"reference\":";
    write_trace(out, reference);
    out << ",\"actual\":";
    if (actual_executed)
      write_trace(out, actual);
    else
      out << "null";
    out << "}\n";
    if (!out)
      throw std::runtime_error("oracle report write failed");
  }
};

template <class Case>
void evaluate(report &result, [[maybe_unused]] const char *path) {
  result.literal_noexcept = noexcept(
      literal<Case>(std::declval<typename Case::seed &>(),
                    std::declval<const typename Case::environment &>()));
  result.reference = o::capture(
      [](o::trace &t) {
        t.fail_guard = fail_guard;
        typename Case::seed source{&t};
        auto environment = make_environment<Case>(t);
        (void)literal<Case>(source, environment);
      },
      fail_call, fail_domain);
#if !defined(ORACLE_LITERAL_ONLY)
  if constexpr (requires(typename Case::seed &source,
                         const typename Case::environment &env) {
                  oracle_provider::transform(source, env);
                }) {
    result.supported = true;
    result.actual_noexcept = noexcept(oracle_provider::transform(
        std::declval<typename Case::seed &>(),
        std::declval<const typename Case::environment &>()));
    result.same_type =
        std::same_as<decltype(literal<Case>(
                         std::declval<typename Case::seed &>(),
                         std::declval<const typename Case::environment &>())),
                     decltype(oracle_provider::transform(
                         std::declval<typename Case::seed &>(),
                         std::declval<const typename Case::environment &>()))>;
    result.actual_execution_started = true;
    result.save(
        path); // preserve static evidence even if the actual call terminates
    result.actual = o::capture(
        [](o::trace &t) {
          t.fail_guard = fail_guard;
          typename Case::seed source{&t};
          auto environment = make_environment<Case>(t);
          (void)oracle_provider::transform(source, environment);
        },
        fail_call, fail_domain);
    result.actual_executed = true;
    result.match = result.same_type &&
                   result.actual_noexcept == result.literal_noexcept &&
                   result.actual.balanced() &&
                   result.reference.same_events(result.actual) &&
                   result.reference.moves == result.actual.moves &&
                   result.reference.copies == result.actual.copies;
  }
#endif
}

int main(int argc, char **argv) {
  using namespace boost::ut;
  if (argc != 2) {
    std::cerr << "report path required\n";
    return 2;
  }
  report result;
  evaluate<C>(result, argv[1]);
  result.save(argv[1]);
  "literal oracle returns with balanced lifetimes"_test = [&] {
    expect(result.reference.balanced());
    expect(eq(result.reference.threw,
              fail_call >= 0 || fail_domain >= 0 || fail_guard >= 0));
  };
#if !defined(ORACLE_LITERAL_ONLY)
  "actual public CPO matches literal expression"_test = [&] {
    expect(result.supported);
    expect(result.actual_executed);
    if (result.actual_executed) {
      expect(result.same_type);
      expect(eq(result.actual_noexcept, result.literal_noexcept));
      expect(eq(result.actual.moves, result.reference.moves));
      expect(eq(result.actual.copies, result.reference.copies));
      expect(result.reference.same_events(result.actual));
      expect(result.actual.balanced());
    }
  };
#endif
}
