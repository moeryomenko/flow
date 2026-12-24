#include "git-process.hpp"

#include <array>
#include <chrono>
#include <string>
#include <unistd.h>

int main(int argc, char **argv) {
  if (argc != 3)
    return 2;
  close(STDIN_FILENO);
  close(STDOUT_FILENO);
  close(STDERR_FILENO);
  std::array args{std::string{"--version"}};
  auto const result =
      flow::format::run_git(argv[1], args, argv[2], {}, std::chrono::seconds{5},
                            1024, []() noexcept { return false; });

  return result && result->starts_with("git version ") ? 0 : 1;
}
