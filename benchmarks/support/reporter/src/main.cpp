#include "report.hpp"
#include <fstream>
#include <iostream>

int main(int argc, char **argv) {
  using namespace flow::bench;

  const std::map<std::string, format> formats{{"terminal", format::terminal},
                                              {"md", format::markdown},
                                              {"json", format::json},
                                              {"html", format::html}};
  if (argc != 4 || !formats.contains(argv[3])) {
    std::cerr
        << "usage: flow-report BASE.tsv CURRENT.tsv terminal|md|json|html\n";

    return 2;
  }

  std::ifstream a(argv[1]), b(argv[2]);

  auto base = read(a), current = read(b);
  if (!base || !current) {
    std::cerr << (!base ? argv[1] : argv[2]) << ": "
              << (!base ? base.error() : current.error()) << '\n';

    return 2;
  }

  auto result = compare(*base, *current);
  std::cout << render(result, formats.at(argv[3])) << std::flush;

  return std::cout ? result.exit_code : 2;
}
