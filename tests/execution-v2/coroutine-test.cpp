#include <boost/ut.hpp>

bool coroutine_scenario(unsigned index);

int main() {
  using namespace boost::ut;

  "dependent stopped awaitable"_test = [] { expect(coroutine_scenario(0)); };

  "connect awaitables"_test = [] { expect(coroutine_scenario(1)); };

  "connect explicit awaiters"_test = [] { expect(coroutine_scenario(2)); };

  "tasks"_test = [] { expect(coroutine_scenario(3)); };

  "task scheduler"_test = [] { expect(coroutine_scenario(4)); };

  "task scheduler bulk"_test = [] { expect(coroutine_scenario(5)); };

  "forwarded stop"_test = [] { expect(coroutine_scenario(6)); };

  "custom stop"_test = [] { expect(coroutine_scenario(7)); };

  "await completion adaptation"_test = [] { expect(coroutine_scenario(8)); };

  "coroutine frame allocation"_test = [] { expect(coroutine_scenario(9)); };

  "coroutine frame allocation failure"_test = [] {
    expect(coroutine_scenario(10));
  };

  "coroutine argument unwind"_test = [] { expect(coroutine_scenario(11)); };
}
