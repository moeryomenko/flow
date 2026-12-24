#include "git-process.hpp"

#include <boost/ut.hpp>

#include <array>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

using namespace boost::ut;
namespace fs = std::filesystem;

int main(int argc, char **argv) try {
  if (argc != 4)
    return 2;
  fs::path const root{argv[1]};
  fs::path const scratch = root / "scratch";
  std::string const cli{argv[2]};
  std::string const formatter{argv[3]};
  std::ifstream manifest_input(root / "tools/format-toolchain.json",
                               std::ios::binary);
  std::string const manifest{std::istreambuf_iterator<char>{manifest_input},
                             std::istreambuf_iterator<char>{}};
  auto const never = []() noexcept { return false; };
  auto run = [&](std::vector<std::string> const &extra = {}) {
    std::vector<std::string> command{cli,           "staged-check", "--root",
                                     root.string(), "--formatter",  formatter};
    command.insert(command.end(), extra.begin(), extra.end());

    return flow::format::run_command(command, scratch, {},
                                     std::chrono::seconds{90},
                                     std::size_t{4} * 1024 * 1024, never);
  };
  auto stage = [&](std::vector<std::string> const &paths) {
    std::vector<std::string> args{"add", "--"};
    args.insert(args.end(), paths.begin(), paths.end());

    return flow::format::run_git(root, args, scratch, {},
                                 std::chrono::seconds{10},
                                 std::size_t{1024} * 1024, never);
  };

  "strict writes match across checkouts and job counts"_test = [&] {
    auto const first = root / "cross-one";
    auto const second = root / "cross-two";
    auto const source = [](fs::path const &checkout) {
      return checkout / "src/source.cpp";
    };
    auto const read = [&](fs::path const &checkout) {
      std::ifstream input(source(checkout), std::ios::binary);

      return std::string{std::istreambuf_iterator<char>{input}, {}};
    };
    auto const invoke = [&](fs::path const &checkout, std::string const &mode,
                            int jobs) {
      std::vector<std::string> command{cli,
                                       mode,
                                       "--root",
                                       checkout.string(),
                                       "--formatter",
                                       formatter,
                                       "--build-dir",
                                       "build/format",
                                       "--jobs",
                                       std::to_string(jobs),
                                       "src/source.cpp"};
      return flow::format::run_command(command, scratch, {},
                                       std::chrono::seconds{90},
                                       std::size_t{4} * 1024 * 1024, never);
    };
    constexpr auto mode =
        fs::perms::owner_read | fs::perms::owner_write | fs::perms::group_read;
    auto const permission = [&](fs::path const &checkout) {
      return fs::status(source(checkout)).permissions() & fs::perms::mask;
    };

    for (auto const &checkout : {first, second}) {
      fs::permissions(source(checkout), mode, fs::perm_options::replace);
      auto const original = read(checkout);
      auto const dirty = invoke(checkout, "check", 2);

      expect(!dirty);
      if (!dirty) {
        expect(dirty.error().find("exit=1") != std::string::npos);
        expect(dirty.error().find("formatting changes required") !=
               std::string::npos);
      }
      expect(eq(read(checkout), original));
      expect(permission(checkout) == mode);
    }

    auto const original = read(first);
    std::string formatted;

    for (auto const &[checkout, jobs] :
         {std::pair{first, 1}, std::pair{second, 2}, std::pair{first, 4},
          std::pair{second, 8}}) {
      auto const result = invoke(checkout, "write", jobs);

      expect(result.has_value()) << fatal;

      auto const bytes = read(checkout);

      expect(bytes != original);
      if (!formatted.empty())
        expect(eq(bytes, formatted));
      formatted = bytes;
      expect(permission(checkout) == mode);
    }

    for (auto const &checkout : {first, second}) {
      expect(eq(read(checkout), formatted));
      expect(permission(checkout) == mode);
      expect(invoke(checkout, "check", 2).has_value());
    }
  };

  "reject dirty index when working file is formatted"_test = [&] {
    auto result = run();

    expect(!result);
    if (!result)
      expect(result.error().find("formatting changes required") !=
             std::string::npos);
  };

  "use formatted index when working file is invalid"_test = [&] {
    expect(stage({"src/source.cpp"}).has_value());
    std::ofstream{root / "src/source.cpp"} << "#error unstaged source\n";
    auto result = run();

    expect(result.has_value());
  };

  "use indexed headers and pinned manifest"_test = [&] {
    std::ofstream{root / "src/source.cpp"}
        << "#include \"value.hpp\"\n\nint main() { return VALUE; }\n";
    std::ofstream{root / "src/value.hpp"}
        << "#pragma once\n\nconstexpr int VALUE = 0;\n";
    expect(stage({"src/source.cpp", "src/value.hpp"}).has_value());
    std::ofstream{root / "src/value.hpp"} << "#error unstaged header\n";
    std::ofstream{root / "tools/format-toolchain.json"} << "{}\n";
    auto result = run();

    expect(result.has_value());
  };

  "use explicit header translation unit with generated inputs"_test = [&] {
    fs::create_directories(root / "build/format/generated");
    std::ofstream{root / "build/format/generated/config.hpp"}
        << "#pragma once\n";
    std::ofstream{root / "src/source.cpp"} << "#include \"value.hpp\"\n";
    std::ofstream{root / "src/value.hpp"}
        << "#if FEATURE != 1\n#error missing feature\n#endif\n#include "
           "\"config.hpp\"\nint example();\n";
    {
      std::ofstream database(root / "build/format/compile_commands.json");
      database
          << "[{\"directory\":" << std::quoted(root.string())
          << ",\"file\":" << std::quoted((root / "src/source.cpp").string())
          << ",\"arguments\":[\"g++\",\"-std=c++23\",\"-DFEATURE=1\",\"-I\","
          << std::quoted((root / "build/format/generated").string())
          << ",\"-c\"," << std::quoted((root / "src/source.cpp").string())
          << "]}]";
    }
    expect(stage({"src/source.cpp", "src/value.hpp"}).has_value());
    expect(!run());
    expect(run({"--header-tu", "src/value.hpp=src/source.cpp"}).has_value());
  };

  "hook consumes header translation unit environment"_test = [&] {
    auto const checkout = root / "cross-one";
    auto const unit = checkout / "src/source.cpp";
    auto const header = checkout / "src/value.hpp";
    std::ofstream{unit} << "#include \"value.hpp\"\n";
    std::ofstream{header}
        << "#if FEATURE != 1\n#error missing feature\n#endif\nint example();\n";
    {
      std::ofstream database(checkout / "build/format/compile_commands.json");
      database
          << "[{\"directory\":" << std::quoted(checkout.string())
          << ",\"file\":" << std::quoted(unit.string())
          << ",\"arguments\":[\"g++\",\"-std=c++23\",\"-DFEATURE=1\",\"-c\","
          << std::quoted(unit.string()) << "]}]";
    }

    std::vector<std::string> add{"add", "--", "src/source.cpp",
                                 "src/value.hpp"};
    expect(flow::format::run_git(checkout, add, scratch, {},
                                 std::chrono::seconds{10},
                                 std::size_t{1024} * 1024, never)
               .has_value());
    std::vector<std::string> commit{
        "-c",     "commit.gpgsign=false",
        "-c",     "user.name=Fixture",
        "-c",     "user.email=fixture@example.invalid",
        "commit", "-m",
        "fixture"};
    expect(flow::format::run_git(checkout, commit, scratch, {},
                                 std::chrono::seconds{10},
                                 std::size_t{1024} * 1024, never)
               .has_value());
    std::ofstream{header} << "#if FEATURE != 1\n#error missing "
                             "feature\n#endif\nint example(int x);\n";
    expect(flow::format::run_git(checkout, add, scratch, {},
                                 std::chrono::seconds{10},
                                 std::size_t{1024} * 1024, never)
               .has_value());
    std::vector<std::string> command{
        cli, "hook", "--root", checkout.string(), "--formatter", formatter};
    setenv("SCHED_FLOW_FORMAT_BUILD_DIRS", "[\"build/format\"]", 1);
    unsetenv("SCHED_FLOW_FORMAT_HEADER_TUS");
    auto without = flow::format::run_command(
        command, scratch, {}, std::chrono::seconds{90},
        std::size_t{4} * 1024 * 1024, never);
    expect(!without);
    if (!without)
      expect(without.error().find("frontend rejected input") !=
             std::string::npos);
    setenv("SCHED_FLOW_FORMAT_HEADER_TUS", "[\"src/value.hpp=src/source.cpp\"]",
           1);
    auto with = flow::format::run_command(command, scratch, {},
                                          std::chrono::seconds{90},
                                          std::size_t{4} * 1024 * 1024, never);
    expect(with.has_value());
    if (!with)
      std::cerr << with.error() << '\n';
    unsetenv("SCHED_FLOW_FORMAT_BUILD_DIRS");
    unsetenv("SCHED_FLOW_FORMAT_HEADER_TUS");
  };

  "write and check source with generated header preserve header bytes"_test =
      [&] {
        auto const checkout = root / "cross-two";
        auto const unit = checkout / "src/source.cpp";
        auto const header = checkout / "src/value.hpp";
        fs::create_directories(checkout / "build/format/generated");
        std::ofstream{checkout / "build/format/generated/config.hpp"}
            << "#define GENERATED 42\n";
        std::string const original =
            "#include \"config.hpp\"\nint  example(){return GENERATED;}\n";
        std::ofstream{header} << original;
        std::ofstream{unit}
            << "#include \"value.hpp\"\nstatic_assert(FEATURE == 1);\n";
        {
          std::ofstream database(checkout /
                                 "build/format/compile_commands.json");
          database << "[{\"directory\":" << std::quoted(checkout.string())
                   << ",\"file\":" << std::quoted(unit.string())
                   << ",\"arguments\":[\"g++\",\"-std=c++23\",\"-DFEATURE=1\","
                      "\"-I\","
                   << std::quoted(
                          (checkout / "build/format/generated").string())
                   << ",\"-c\"," << std::quoted(unit.string()) << "]}]";
        }

        std::vector<std::string> add{"add", "--", "src/source.cpp",
                                     "src/value.hpp"};
        expect(flow::format::run_git(checkout, add, scratch, {},
                                     std::chrono::seconds{10},
                                     std::size_t{1024} * 1024, never)
                   .has_value());
        auto invoke = [&](std::string const &mode) {
          std::vector<std::string> command{cli,
                                           mode,
                                           "--root",
                                           checkout.string(),
                                           "--formatter",
                                           formatter,
                                           "--build-dir",
                                           "build/format",
                                           "src/source.cpp"};
          return flow::format::run_command(command, scratch, {},
                                           std::chrono::seconds{90},
                                           std::size_t{4} * 1024 * 1024, never);
        };
        auto write = invoke("write");

        expect(write.has_value());
        if (!write)
          std::cerr << write.error() << '\n';
        auto check = invoke("check");

        expect(check.has_value());
        if (!check)
          std::cerr << check.error() << '\n';
        std::ifstream input(header, std::ios::binary);
        expect(eq(std::string(std::istreambuf_iterator<char>{input}, {}),
                  original));
      };
  "reject invalid header translation unit mappings"_test = [&] {
    for (auto const &mapping :
         {"src/value.hpp", "../value.hpp=src/source.cpp",
          "src/value.hpp=src/missing.cpp", "src/source.cpp=src/source.cpp"}) {
      auto result = run({"--header-tu", mapping});

      expect(!result) << mapping;
    }

    auto duplicate = run({"--header-tu", "src/value.hpp=src/source.cpp",
                          "--header-tu", "src/value.hpp=src/source.cpp"});
    expect(!duplicate);
    std::ofstream{root / "src/uncompiled.cpp"} << "int unused;\n";
    expect(stage({"src/uncompiled.cpp"}).has_value());

    auto missing = run({"--header-tu", "src/value.hpp=src/uncompiled.cpp"});

    expect(!missing);
    if (!missing)
      expect(missing.error().find("invalid header translation unit mapping") !=
             std::string::npos);
  };

  "reject staged frontend parse errors"_test = [&] {
    std::ofstream{root / "src/source.cpp"} << "int x = ;\n";
    expect(stage({"src/source.cpp"}).has_value());

    auto result = run();

    expect(!result);
    if (!result)
      expect(result.error().find("frontend rejected input") !=
             std::string::npos);
  };

  "reject staged protected-region edits"_test = [&] {
    std::ofstream{root / "src/source.cpp"} << "void f(int x){\n // wsl-"
                                              "off\n x   ++;\n // wsl-"
                                              "on\n}\n";
    expect(stage({"src/source.cpp"}).has_value());

    auto result = run();

    expect(!result);
    if (!result)
      expect(result.error().find("touches protected source") !=
             std::string::npos);
  };

  "local fallback is explicit and still verifies parsing"_test = [&] {
    std::ofstream{root / "tools/format-toolchain.json"} << manifest;
    std::string const protected_source = "void f(int x){\n // wsl-"
                                         "off\n x   ++;\n // wsl-"
                                         "on\n}\n";
    std::ofstream{root / "src/source.cpp"} << protected_source;
    auto local = [&](std::vector<std::string> const &extra) {
      std::vector<std::string> command{cli,           "write",       "--root",
                                       root.string(), "--formatter", formatter};
      command.insert(command.end(), extra.begin(), extra.end());
      command.emplace_back("src/source.cpp");

      return flow::format::run_command(command, scratch, {},
                                       std::chrono::seconds{90},
                                       std::size_t{4} * 1024 * 1024, never);
    };
    auto read_source = [&] {
      std::ifstream input(root / "src/source.cpp", std::ios::binary);

      return std::string{std::istreambuf_iterator<char>{input}, {}};
    };
    expect(!local({}));
    expect(eq(read_source(), protected_source));
    fs::create_directories(root / "build/custom-recipes");
    auto fallback = local({"--allow-wsl-only", "--recipe-include",
                           (root / "build/custom-recipes").string()});
    expect(fallback.has_value());
    if (fallback) {
      expect(fallback->output.find("local fallback enabled") !=
             std::string::npos);
      expect(fallback->diagnostics.find("using WSL-only") != std::string::npos);
    }

    std::ifstream source(root / "src/source.cpp");
    expect(eq(std::string(std::istreambuf_iterator<char>{source}, {}),
              protected_source));
    std::ofstream{root / "src/source.cpp"} << "int x = ;\n";
    auto invalid = local({"--allow-wsl-only"});

    expect(!invalid);
    if (!invalid)
      expect(invalid.error().find("frontend rejected input") !=
             std::string::npos);
    expect(eq(read_source(), std::string{"int x = ;\n"}));
    std::ofstream{root / "src/source.cpp"} << "int x = ;\n";
    auto invalid_strict = local({});

    expect(!invalid_strict);
    if (!invalid_strict)
      expect(invalid_strict.error().find("frontend rejected input") !=
             std::string::npos);
    expect(eq(read_source(), std::string{"int x = ;\n"}));
    expect(!local({"--recipe-include", "../foreign"}));
    expect(!run({"--allow-wsl-only"}));
    expect(!run({"--recipe-include", "build/custom-recipes"}));
  };

  "local recipe include supplies synthetic consumer context"_test = [&] {
    fs::create_directories(root / "tests/compiler/consumer");
    std::ofstream{root / "tests/compiler/consumer/main.cpp"}
        << "#include \"plan.hpp\"\n\nint main() { return plan; }\n";
    std::ofstream{root / "build/custom-recipes/plan.hpp"}
        << "constexpr int plan = 0;\n";
    expect(stage({"tests/compiler/consumer/main.cpp"}).has_value());
    std::vector<std::string> command{cli,
                                     "check",
                                     "--root",
                                     root.string(),
                                     "--formatter",
                                     formatter,
                                     "--recipe-include",
                                     "build/custom-recipes",
                                     "tests/compiler/consumer/main.cpp"};
    auto result = flow::format::run_command(
        command, scratch, {}, std::chrono::seconds{90},
        std::size_t{4} * 1024 * 1024, never);
    expect(result.has_value());
  };

  "reject malformed indexed manifest"_test = [&] {
    std::ofstream{root / "tools/format-toolchain.json"} << "{}";
    expect(stage({"tools/format-toolchain.json"}).has_value());

    auto result = run();

    expect(!result);
    if (!result)
      expect(result.error().find("invalid formatter manifest") !=
             std::string::npos);
  };

  "hook ignores non-C++ files and checks mixed changes"_test = [&] {
    std::ofstream{root / "tools/format-toolchain.json"} << manifest;
    std::ofstream{root / "src/source.cpp"} << "int main() { return 0; }\n";
    expect(
        stage({"tools/format-toolchain.json", "src/source.cpp"}).has_value());
    std::array commit{std::string{"-c"},
                      std::string{"commit.gpgsign=false"},
                      std::string{"-c"},
                      std::string{"user.name=Fixture"},
                      std::string{"-c"},
                      std::string{"user.email=fixture@example.invalid"},
                      std::string{"commit"},
                      std::string{"-m"},
                      std::string{"fixture"}};
    expect(flow::format::run_git(root, commit, scratch, {},
                                 std::chrono::seconds{10},
                                 std::size_t{1024} * 1024, never)
               .has_value());
    auto hook = [&](bool with_formatter) {
      std::vector<std::string> command{cli, "hook", "--root", root.string()};
      if (with_formatter) {
        command.emplace_back("--formatter");
        command.push_back(formatter);
      }

      return flow::format::run_command(command, scratch, {},
                                       std::chrono::seconds{90},
                                       std::size_t{4} * 1024 * 1024, never);
    };
    std::ofstream{root / "notes.txt"} << "non-C++ input\n";
    expect(stage({"notes.txt"}).has_value());
    expect(hook(false).has_value());
    std::ofstream{root / "src/source.cpp"} << "int main() { return 1; }\n";
    expect(stage({"src/source.cpp"}).has_value());
    expect(hook(true).has_value());
    std::ofstream{root / "src/source.cpp"} << "int main(){return 2;}\n";
    expect(stage({"src/source.cpp"}).has_value());
    expect(!hook(true));
  };

} catch (std::exception const &error) {
  std::cerr << error.what() << '\n';

  return 1;
}
