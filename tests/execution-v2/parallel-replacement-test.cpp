#include "parallel-replacement-scenarios.hpp"

#include <boost/ut.hpp>
#include <cstdio>
#include <exception>
#include <string_view>

int main(int argc, char **argv) try {
  namespace fixture = flow::test::parallel_replacement;
  if (argc == 2 && std::string_view(argv[1]) == "missing")
    return fixture::missing_backend();

  using namespace boost::ut;

  for (const auto &entry : fixture::cases()) {
    test(entry.name) = [entry] {
      const auto passed = entry.invoke();

      expect(passed);
      if (entry.check_retirement)
        expect(fixture::retired()) << "backend must be released";
    };
  }

  return cfg<override>.run();
} catch (const std::exception &error) {
  std::fprintf(stderr, "%s\n", error.what());

  return 1;
}
