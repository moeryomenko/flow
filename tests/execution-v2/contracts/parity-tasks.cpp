#include <string_view>

bool coroutine_scenario(unsigned index);

int main(int argc, char **argv) {
  if (argc != 2)
    return 2;

  const std::string_view id(argv[1]);
  if (id == "EX-089")
    return !(coroutine_scenario(0) && coroutine_scenario(1) &&
             coroutine_scenario(2) && coroutine_scenario(8));
  if (id == "EX-093")
    return !(coroutine_scenario(4) && coroutine_scenario(5));
  if (id == "EX-094")
    return !(coroutine_scenario(3) && coroutine_scenario(6) &&
             coroutine_scenario(7) && coroutine_scenario(9) &&
             coroutine_scenario(10) && coroutine_scenario(11));

  return 2;
}
