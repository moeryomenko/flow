#include "parallel-replacement-scenarios.hpp"

#include <cstdlib>
#include <string_view>

int main(int argc, char **argv) {
  namespace fixture = flow::test::parallel_replacement;

  if (argc == 2 && std::string_view(argv[1]) == "missing")
    return fixture::missing_backend();

  for (const auto &entry : fixture::cases()) {
    if (!entry.invoke())
      return EXIT_FAILURE;
    if (entry.check_retirement && !fixture::retired())
      return EXIT_FAILURE;
  }

  return EXIT_SUCCESS;
}
