#include "affine_fixture.hpp"
#include "child_process.hpp"

#include <chrono>
#include <fstream>
#include <iterator>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <unistd.h>
#include <utility>

namespace flow::bench::perf_obs02 {
namespace {

using namespace std::chrono_literals;

std::string read(const std::filesystem::path &path) {
  std::ifstream input(path);
  if (!input)
    throw std::runtime_error("cannot read fixture output");

  return {std::istreambuf_iterator<char>{input}, {}};
}
} // namespace

nlohmann::json observation::receipt(int expected_exit) const {
  if (exit_code != expected_exit)
    throw std::runtime_error("unexpected exit " + std::to_string(exit_code) +
                             ": " + diagnostic);

  return nlohmann::json::parse(output);
}

fixture::fixture(std::string binary)
    : binary_(std::move(binary)),
      directory_(std::filesystem::current_path() /
                 ("perf-affine-test-" + std::to_string(getpid()))) {
  if (!std::filesystem::create_directory(directory_))
    throw std::runtime_error("affine test directory already exists");
}

fixture::~fixture() {
  std::error_code error;
  std::filesystem::remove_all(directory_, error);
}

observation fixture::invoke(std::vector<std::string> arguments) const {
  arguments.insert(arguments.begin(), binary_);
  const auto output = directory_ / "receipt.json";
  const auto diagnostic = directory_ / "stderr.txt";

  auto child = profiling::child_process::launch(arguments, output, diagnostic);
  if (!child)
    throw std::runtime_error(child.error());

  const auto deadline = std::chrono::steady_clock::now() + 15s;

  const auto status =
      child->wait_until(deadline, []() noexcept { return false; });
  if (!status)
    throw std::runtime_error(status.error());
  if (status->signal)
    throw std::runtime_error("affine child terminated by signal " +
                             std::to_string(status->signal));

  return {status->exit_code, read(output), read(diagnostic)};
}

} // namespace flow::bench::perf_obs02
