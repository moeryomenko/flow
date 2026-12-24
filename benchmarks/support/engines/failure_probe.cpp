#include <boost/ut.hpp>

int main() {
  try {
    using namespace boost::ut;

    "intentional failure reports a nonzero exit"_test = [] { expect(false); };
  } catch (...) {
    return 1;
  }
}
