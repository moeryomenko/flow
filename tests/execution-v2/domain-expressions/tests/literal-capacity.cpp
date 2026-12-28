#include "trace-fixture.hpp"
#include <boost/ut.hpp>
using namespace boost::ut;
namespace cases = domain_cases;
template <int N, bool Throwing = false> void check_literal(int fail_call = -1) {
  using S = cases::scenario<N, Throwing>;
  auto result = cases::run(
      [](cases::trace &t) {
        (void)cases::literal_expression<N>::template call<S>(
            typename S::seed{&t}, typename S::environment{&t});
      },
      fail_call);
  expect(eq(result.moves, 0));
  expect(eq(result.threw, fail_call >= 0));
  for (auto live : result.live)
    expect(eq(live, 0));
}
int main() {
  "literal oracles fit buffers for 33 36 and 67 calls"_test = [] {
    check_literal<30>();
    check_literal<33>();
    check_literal<64>();
  };
  "long literal oracle unwinds without live nodes"_test = [] {
    check_literal<33, true>(31);
  };
}
