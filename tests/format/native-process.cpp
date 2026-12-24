#include "child_process.hpp"
#include "format-pass.hpp"
#include "git-process.hpp"
#include "staged.hpp"

#include <boost/ut.hpp>

#include <array>
#include <chrono>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <iostream>
#include <string>
#include <string_view>

using namespace boost::ut;
namespace fs = std::filesystem;

int main(int argc, char **argv) try {
  if (argc != 5)
    return 2;
  fs::path const repo{argv[1]};
  fs::path const scratch{argv[2]};
  fs::path const probe{argv[3]};
  auto const never = []() noexcept { return false; };
  auto const interrupted = []() noexcept { return true; };

  "collect real staged Git bytes"_test = [&] {
    flow::format::git_runner runner = [&](auto args, auto input) {
      return flow::format::run_git(repo, args, scratch, input,
                                   std::chrono::seconds{5},
                                   std::size_t{1024} * 1024, never);
    };
    auto const files = flow::format::read_staged(runner);

    expect(files.has_value());
    if (files) {
      expect(eq(files->size(), std::size_t{1}));
      expect(eq(files->at(0).path, std::string{"a\nname.hpp"}));
      expect(eq(files->at(0).contents, std::string{"staged content\n"}));
    }
    expect(fs::is_empty(scratch));
  };

  "collect complete indexed source snapshot"_test = [&] {
    flow::format::git_runner runner = [&](auto args, auto input) {
      return flow::format::run_git(repo, args, scratch, input,
                                   std::chrono::seconds{5},
                                   std::size_t{1024} * 1024, never);
    };
    auto snapshot = flow::format::read_staged_snapshot(runner);

    expect(snapshot.has_value());
    if (snapshot) {
      expect(!snapshot->index.empty());
      expect(eq(snapshot->files.size(), std::size_t{1}));
      if (!snapshot->files.empty()) {
        expect(eq(snapshot->files[0].path, std::string{"a\nname.hpp"}));
        expect(
            eq(snapshot->files[0].contents, std::string{"staged content\n"}));
      }
    }
  };

  "handle closed standard descriptors"_test = [&] {
    auto const output = scratch / "closed-output";
    auto const errors = scratch / "closed-errors";
    {
      std::array command{std::string{argv[4]}, repo.string(), scratch.string()};
      auto child = flow::bench::profiling::child_process::launch(
          command, output, errors);
      expect(child.has_value());
      if (child) {
        auto const status = child->wait_until(
            std::chrono::steady_clock::now() + std::chrono::seconds{5}, never);
        expect(status.has_value());
        if (status)
          expect(status->success());
      }
    }
    fs::remove(output);
    fs::remove(errors);
    expect(fs::is_empty(scratch));
  };

  "formatter reports signal and timeout without updating"_test = [&] {
    for (auto const &[mode, expected] :
         {std::pair{"signal", "signal=15"},
          {"wait", "command process timed out"}}) {
      std::array sandbox{probe.string(), std::string{mode}};
      std::map<std::string, flow::format::source_context> contexts{
          {"example.cpp", {{}, std::nullopt}}};
      std::map<std::string, std::string> inputs{{"example.cpp", "int x;\n"}};
      bool updated = false;
      flow::format::formatter_runner runner = [&](auto args, auto input) {
        return flow::format::run_command(
            args, scratch, input, std::chrono::milliseconds{250}, 65536, never);
      };
      flow::format::snapshot_update update =
          [&](auto const &) -> std::expected<void, std::string> {
        updated = true;

        return {};
      };
      auto const result = flow::format::format_twice(sandbox, contexts, inputs,
                                                     runner, update, 1);
      expect(!result);
      if (!result) {
        expect(result.error().find("formatter failed for example.cpp") !=
               std::string::npos);
        expect(result.error().find(expected) != std::string::npos)
            << result.error();
      }
      expect(!updated);
      expect(fs::is_empty(scratch));
    }
  };

  "reject oversized process output"_test = [&] {
    std::array args{std::string{"--version"}};
    auto const result = flow::format::run_git(
        repo, args, scratch, {}, std::chrono::seconds{5}, 1, never);
    expect(!result);
    if (!result)
      expect(eq(result.error(), std::string{"process output limit exceeded"}));
    expect(fs::is_empty(scratch));
  };

  "report process failure"_test = [&] {
    std::array args{std::string{"--invalid-flow-option"}};
    auto const result =
        flow::format::run_git(repo, args, scratch, {}, std::chrono::seconds{5},
                              std::size_t{1024} * 1024, never);
    expect(!result);
    if (!result)
      expect(result.error().starts_with("Git process failed:"));
    expect(fs::is_empty(scratch));
  };

  "reject oversized process input"_test = [&] {
    std::array args{std::string{"--version"}};
    auto const result = flow::format::run_git(
        repo, args, scratch, "abc", std::chrono::seconds{5}, 2, never);
    expect(!result);
    if (!result)
      expect(eq(result.error(), std::string{"invalid Git process options"}));
    expect(fs::is_empty(scratch));
  };
  auto const fake_bin = scratch / "fake-bin";
  fs::create_directory(fake_bin);
  if (!fs::exists(fake_bin / "git"))
    fs::create_symlink(probe, fake_bin / "git");
  char const *old_path = std::getenv("PATH");
  std::string const saved_path = old_path ? old_path : "";
  if (setenv("PATH", fake_bin.c_str(), 1) != 0)
    return 2;
  "drain both process streams"_test = [&] {
    std::array args{std::string{"emit"}};
    auto const result =
        flow::format::run_git(repo, args, scratch, {}, std::chrono::seconds{5},
                              std::size_t{256} * 1024, never);
    expect(result.has_value());
    if (result)
      expect(eq(result->size(), std::size_t{128} * 1024));
    std::array command{(fake_bin / "git").string(), std::string{"-C"},
                       repo.string(), std::string{"emit"}};
    auto const captured =
        flow::format::run_command(command, scratch, {}, std::chrono::seconds{5},
                                  std::size_t{256} * 1024, never);
    expect(captured.has_value());
    if (captured) {
      expect(eq(captured->output.size(), std::size_t{128} * 1024));
      expect(eq(captured->diagnostics.size(), std::size_t{128} * 1024));
    }
  };

  "bound diagnostic output"_test = [&] {
    std::array args{std::string{"errors"}};
    auto const result = flow::format::run_git(
        repo, args, scratch, {}, std::chrono::seconds{5}, 1024, never);
    expect(!result);
    if (!result)
      expect(eq(result.error(), std::string{"process output limit exceeded"}));
  };

  "stop timed out child"_test = [&] {
    std::array args{std::string{"unused"}};
    auto const result = flow::format::run_git(
        repo, args, scratch, {}, std::chrono::milliseconds{50}, 1024, never);
    expect(!result);
    if (!result)
      expect(eq(result.error(), std::string{"Git process timed out"}));
  };

  "stop interrupted child"_test = [&] {
    std::array args{std::string{"unused"}};
    auto const result = flow::format::run_git(
        repo, args, scratch, {}, std::chrono::seconds{5}, 1024, interrupted);
    expect(!result);
    if (!result)
      expect(eq(result.error(), std::string{"Git process interrupted"}));
  };
  if (setenv("PATH", saved_path.c_str(), 1) != 0)
    return 2;
  fs::remove(fake_bin / "git");
  fs::remove(fake_bin);
  expect(fs::is_empty(scratch));
} catch (std::exception const &error) {
  std::cerr << "native process test: " << error.what() << '\n';

  return 1;
} catch (...) {
  std::cerr << "native process test: unknown exception\n";

  return 1;
}
