#include "git-process.hpp"
#include "prepare.hpp"

#include <boost/ut.hpp>

#include <array>
#include <chrono>
#include <cstddef>
#include <exception>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <string>
#include <sys/file.h>
#include <unistd.h>
#include <vector>

using namespace boost::ut;
namespace fs = std::filesystem;

namespace {

struct descriptor {
  int value;
  ~descriptor() {
    if (value >= 0)
      close(value);
  }
};
} // namespace

int main(int argc, char **argv) try {
  if (argc != 3)
    return 2;
  fs::path const fixture{argv[1]};
  auto const source = fs::canonical(fixture / "source");
  auto const clang = fs::canonical(fixture / "clang");
  auto const never = []() noexcept { return false; };

  "prepare configures and builds recipe target"_test = [&] {
    std::vector<std::vector<std::string>> commands;
    flow::format::command_runner runner =
        [&](auto args) -> std::expected<std::string, std::string> {
      commands.emplace_back(args.begin(), args.end());

      return "";
    };
    auto const result = flow::format::prepare(source, 3, clang, runner);

    expect(result.has_value());
    expect(eq(commands.size(), std::size_t{2}));
    if (commands.size() == 2) {
      std::vector<std::string> const configure{
          "cmake", "--preset",      "format",
          "-S",    source.string(), "-DClang_DIR=" + clang.string()};
      std::vector<std::string> const build{"cmake",
                                           "--build",
                                           (source / "build/format").string(),
                                           "--target",
                                           "flow-format-recipes",
                                           "--parallel",
                                           "3"};
      expect(eq(commands[0].size(), configure.size()));
      expect(eq(commands[1].size(), build.size()));
      if (commands[0].size() == configure.size())
        for (std::size_t i = 0; i < configure.size(); ++i)
          expect(eq(commands[0][i], configure[i]));
      if (commands[1].size() == build.size())
        for (std::size_t i = 0; i < build.size(); ++i)
          expect(eq(commands[1][i], build[i]));
    }
  };

  "reject invalid prepare inputs before starting a command"_test = [&] {
    int calls = 0;
    flow::format::command_runner runner =
        [&](auto) -> std::expected<std::string, std::string> {
      ++calls;

      return "";
    };
    expect(!flow::format::prepare(source, 0, clang, runner));
    expect(!flow::format::prepare(source, 1, fixture / "missing", runner));
    expect(!flow::format::prepare(fixture / "missing", 1, clang, runner));
    expect(eq(calls, 0));
  };

  "propagate configure and build failures"_test = [&] {
    for (int fail_at : {1, 2}) {
      int calls = 0;
      flow::format::command_runner runner =
          [&](auto) -> std::expected<std::string, std::string> {
        if (++calls == fail_at)
          return std::unexpected{"injected failure"};
        return "";
      };
      auto const result = flow::format::prepare(source, 1, clang, runner);

      expect(!result);
      if (!result)
        expect(result.error().find("injected failure") != std::string::npos);
      expect(eq(calls, fail_at));
    }
  };

  "CLI reports unavailable clang package"_test = [&] {
    std::array command{
        std::string{argv[2]},       std::string{"prepare"},
        std::string{"--root"},      source.string(),
        std::string{"--clang-dir"}, (fixture / "missing").string()};
    auto const result =
        flow::format::run_command(command, fixture / "scratch", {},
                                  std::chrono::seconds{5}, 65536, never);
    expect(!result);
    if (!result)
      expect(result.error().find("ClangConfig.cmake missing") !=
             std::string::npos);
  };

  "CLI help identifies native prepare"_test = [&] {
    std::array command{std::string{argv[2]}, std::string{"--help"}};
    auto const result =
        flow::format::run_command(command, fixture / "scratch", {},
                                  std::chrono::seconds{5}, 65536, never);
    expect(result.has_value());
    if (result)
      expect(result->output.find("prepare --clang-dir") != std::string::npos);
  };

  "staged check without source changes needs no formatter"_test = [&] {
    std::array command{std::string{argv[2]}, std::string{"staged-check"},
                       std::string{"--root"}, source.string()};
    auto const result =
        flow::format::run_command(command, fixture / "scratch", {},
                                  std::chrono::seconds{5}, 65536, never);
    expect(result.has_value());
    if (result)
      expect(result->output.find("0 C/C++ files") != std::string::npos);
  };

  "CLI rejects invalid job counts"_test = [&] {
    std::array command{std::string{argv[2]},       std::string{"prepare"},
                       std::string{"--root"},      source.string(),
                       std::string{"--clang-dir"}, clang.string(),
                       std::string{"--jobs"},      std::string{"0"}};
    auto const result =
        flow::format::run_command(command, fixture / "scratch", {},
                                  std::chrono::seconds{5}, 65536, never);
    expect(!result);
    if (!result)
      expect(result.error().find("--jobs and --timeout must be positive") !=
             std::string::npos);
  };

  "CLI refuses symlinked scratch path"_test = [&] {
    std::array command{
        std::string{argv[2]},       std::string{"prepare"},
        std::string{"--root"},      (fixture / "bad-source").string(),
        std::string{"--clang-dir"}, clang.string()};
    auto const result =
        flow::format::run_command(command, fixture / "scratch", {},
                                  std::chrono::seconds{5}, 65536, never);
    expect(!result);
    if (!result)
      expect(result.error().find("symlinked scratch directory") !=
             std::string::npos);
    expect(!fs::exists(fixture / "external/format"));
  };

  "CLI waits for the shared formatting lock"_test = [&] {
    auto const lock_path = source / ".git/sched-flow-format.lock";
    descriptor const fd{
        open(lock_path.c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600)};
    expect(fd.value >= 0);
    if (fd.value >= 0) {
      auto const locked = flock(fd.value, LOCK_EX | LOCK_NB);

      expect(eq(locked, 0));
      if (locked == 0) {
        std::array command{std::string{argv[2]},       std::string{"prepare"},
                           std::string{"--root"},      source.string(),
                           std::string{"--clang-dir"}, clang.string(),
                           std::string{"--timeout"},   std::string{"1"}};
        auto const result =
            flow::format::run_command(command, fixture / "scratch", {},
                                      std::chrono::seconds{5}, 65536, never);
        expect(!result);
        if (!result)
          expect(
              result.error().find("worktree lock interrupted or timed out") !=
              std::string::npos);
      }
    }
  };

  "same worktree waits while another remains available"_test = [&] {
    auto const lock_path = source / ".git/sched-flow-format.lock";
    descriptor const fd{
        open(lock_path.c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600)};
    expect(fd.value >= 0) << fatal;

    auto const locked = flock(fd.value, LOCK_EX | LOCK_NB);

    expect(eq(locked, 0)) << fatal;

    auto invoke = [&](fs::path const &root) {
      std::array command{std::string{argv[2]},       std::string{"prepare"},
                         std::string{"--root"},      root.string(),
                         std::string{"--clang-dir"}, clang.string(),
                         std::string{"--timeout"},   std::string{"4"}};
      return flow::format::run_command(command, fixture / "scratch", {},
                                       std::chrono::seconds{8}, 65536, never);
    };
    auto waiting =
        std::async(std::launch::async, [&] { return invoke(source); });
    expect(waiting.wait_for(std::chrono::milliseconds{250}) ==
           std::future_status::timeout);
    auto const other = invoke(fs::canonical(fixture / "other"));

    expect(!other);
    if (!other)
      expect(other.error().find("configure format preset") !=
             std::string::npos);
    expect(waiting.wait_for(std::chrono::milliseconds{100}) ==
           std::future_status::timeout);
    expect(eq(flock(fd.value, LOCK_UN), 0));

    auto const released = waiting.get();

    expect(!released);
    if (!released)
      expect(released.error().find("configure format preset") !=
             std::string::npos);
  };

  "CLI refuses an existing recovery journal"_test = [&] {
    auto const journal = source / ".git/sched-flow-format.recovery.json";
    std::ofstream{journal} << "[]";
    std::array command{std::string{argv[2]},       std::string{"prepare"},
                       std::string{"--root"},      source.string(),
                       std::string{"--clang-dir"}, clang.string()};
    auto const result =
        flow::format::run_command(command, fixture / "scratch", {},
                                  std::chrono::seconds{5}, 65536, never);
    expect(!result);
    if (!result)
      expect(result.error().find("interrupted publication requires recovery") !=
             std::string::npos);
    fs::remove(journal);
  };
} catch (std::exception const &error) {
  std::cerr << "native prepare test: " << error.what() << '\n';

  return 1;
} catch (...) {
  std::cerr << "native prepare test: unknown exception\n";

  return 1;
}
