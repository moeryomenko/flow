#include <boost/ut.hpp>

#include "verify.hpp"

#include <array>
#include <cstdint>

int main() {
  using namespace boost::ut;

  "affine verification detects corruption"_test = [] {
    for (std::uint32_t turns : {0U, 1U, 2U, 3U}) {
      std::array<float, 33> a{}, b{};

      for (std::uint32_t i = 0; i < a.size(); ++i) {
        const auto initial = static_cast<float>(i % 1024);
        a[i] = initial + static_cast<float>(turns - turns % 2);
        b[i] = turns == 0
                   ? 0.0F
                   : initial + static_cast<float>(turns - (1 - turns % 2));
      }

      std::uint64_t checksum{};
      expect(verify_affine_pair(a, b, turns, checksum));

      a[7] += 1.0F;
      expect(!verify_affine_pair(a, b, turns, checksum));

      a[7] -= 1.0F;

      b[9] += 1.0F;
      expect(!verify_affine_pair(a, b, turns, checksum));
    }
  };

  return cfg<override>.run();
}
