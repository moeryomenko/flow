#include "check.hpp"
#include "command-line.hpp"
#include "compile-context.hpp"
#include "compile-database.hpp"
#include "context-select.hpp"
#include "format-pass.hpp"
#include "hook-context.hpp"
#include "publish.hpp"
#include "runtime.hpp"
#include "sandbox.hpp"
#include "snapshot.hpp"

#include <boost/ut.hpp>

#include <algorithm>
#include <atomic>
#include <barrier>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>

using namespace boost::ut;
namespace fs = std::filesystem;

int main(int argc, char **argv) try {
  if (argc != 3)
    return 2;
  fs::path const fixture = fs::path{argv[2]} / "runtime-test-fixture";
  fs::create_directories(fixture);
  auto manifest = flow::format::read_runtime_manifest(argv[1]);
  if (!manifest) {
    std::cerr << manifest.error() << '\n';

    return 1;
  }

  auto const input = fixture / "input";
  std::ofstream{input} << "incorrect formatter bytes";

  "reject digest mismatch and remove incomplete runtime"_test = [&] {
    auto const output = fixture / "rejected";
    auto result =
        flow::format::project_runtime(*manifest, input, output, fixture);
    expect(!result);
    expect(!fs::exists(output));
  };

  "reject unsafe manifest before creating a runtime"_test = [&] {
    auto invalid = *manifest;
    invalid.system_files["/usr/../escape"] = std::string(64, '0');
    auto const output = fixture / "unsafe";
    expect(!flow::format::project_runtime(invalid, input, output, fixture));
    expect(!fs::exists(output));
    invalid = *manifest;
    invalid.header_packages["../escape"] = std::string(64, '0');
    expect(!flow::format::project_runtime(invalid, input, output, fixture));
    expect(!fs::exists(output));
  };

  "preserve existing runtime"_test = [&] {
    auto const output = fixture / "existing";
    fs::create_directories(output);
    std::ofstream{output / "marker"} << "keep";
    expect(!flow::format::project_runtime(*manifest, input, output, fixture));
    expect(fs::exists(output / "marker"));
  };

  "reject malformed manifest"_test = [&] {
    auto const malformed = fixture / "malformed.json";
    std::ofstream{malformed} << "{";
    expect(!flow::format::read_runtime_manifest(malformed));
  };

  "sandbox command confines the working directory"_test = [&] {
    auto command = flow::format::sandbox_command("/runtime", "/snapshot", "/db",
                                                 "/src/project");
    expect(command.has_value());
    if (command) {
      expect(eq(command->front(), std::string{"/usr/bin/bwrap"}));
      expect(eq(command->back(), std::string{"/formatter"}));
      expect(std::ranges::find(*command, "/snapshot") != command->end());
      expect(std::ranges::find(*command, "/database") != command->end());
      expect(std::ranges::find(*command, "/src/project") != command->end());
    }
    expect(!flow::format::sandbox_command("/runtime", "/snapshot", "/db",
                                          "/src/../other"));
    expect(!flow::format::sandbox_command("/runtime", "/snapshot", "/db",
                                          "/src-other"));
  };

  "version probe requires the pinned prefix"_test = [&] {
    std::vector<std::string> const base{"sandbox", "formatter"};
    flow::format::sandbox_runner success =
        [&](auto args) -> std::expected<std::string, std::string> {
      expect(eq(args.back(), std::string{"--version"}));

      return "clang-wsl-format " + manifest->clang_wsl_version + " (LLVM " +
             manifest->llvm_version + ", build)";
    };
    expect(flow::format::verify_formatter_version(base, *manifest, success)
               .has_value());
    flow::format::sandbox_runner mismatch =
        [](auto) -> std::expected<std::string, std::string> {
      return "incorrect";
    };
    expect(!flow::format::verify_formatter_version(base, *manifest, mismatch));
    flow::format::sandbox_runner failure =
        [](auto) -> std::expected<std::string, std::string> {
      return std::unexpected{"failed"};
    };
    expect(!flow::format::verify_formatter_version(base, *manifest, failure));
  };

  "formatting runs two complete passes against the updated snapshot"_test =
      [&] {
        std::map<std::string, std::string> originals{{"a.cpp", "one"},
                                                     {"b.cpp", "two"}};
        std::map<std::string, flow::format::source_context> contexts{
            {"a.cpp", {}}, {"b.cpp", {}}};
        std::map<std::string, std::string> snapshot;
        int calls = 0;
        flow::format::formatter_runner runner = [&](auto args, auto input)
            -> std::expected<flow::format::process_output, std::string> {
          ++calls;
          expect(std::ranges::find(args, "--verify-parse") != args.end());
          expect(std::ranges::find(args, "/database") != args.end());
          if (calls <= 2)
            return flow::format::process_output{std::string{input} + "!", {}};
          expect(eq(snapshot.size(), std::size_t{2}));

          return flow::format::process_output{std::string{input}, {}};
        };
        flow::format::snapshot_update update =
            [&](auto const &data) -> std::expected<void, std::string> {
          snapshot = data;

          return {};
        };
        std::vector<std::string> const sandbox{"sandbox"};
        auto result = flow::format::format_twice(sandbox, contexts, originals,
                                                 runner, update, 1);
        expect(result.has_value());
        expect(eq(calls, 4));
        if (result)
          expect(eq(result->at("a.cpp"), std::string{"one!"}));
        flow::format::formatter_runner fallback = [](auto, auto)
            -> std::expected<flow::format::process_output, std::string> {
          return flow::format::process_output{"", ": using WSL-only: reason"};
        };
        expect(!flow::format::format_twice(sandbox, contexts, originals,
                                           fallback, update, 1));
        flow::format::formatter_runner unstable = [](auto, auto input)
            -> std::expected<flow::format::process_output, std::string> {
          return flow::format::process_output{std::string{input} + "!", {}};
        };
        expect(!flow::format::format_twice(sandbox, contexts, originals,
                                           unstable, update, 1));
        expect(!flow::format::format_twice(sandbox, {}, originals, runner,
                                           update, 1));
      };
  "parallel passes join before updating and order diagnostics"_test = [&] {
    std::map<std::string, std::string> const originals{{"a.cpp", "a"},
                                                       {"b.cpp", "b"}};
    std::map<std::string, flow::format::source_context> const contexts{
        {"a.cpp", {}}, {"b.cpp", {}}};
    std::barrier rendezvous{2};
    std::atomic<int> calls{0};
    bool updated = false;
    std::string diagnostics;
    flow::format::formatter_runner runner = [&](auto, auto input)
        -> std::expected<flow::format::process_output, std::string> {
      ++calls;
      rendezvous.arrive_and_wait();

      return flow::format::process_output{std::string{input},
                                          std::string{input}};
    };
    flow::format::snapshot_update update =
        [&](auto const &) -> std::expected<void, std::string> {
      updated = calls.load() == 2;

      return {};
    };
    std::vector<std::string> const sandbox{"sandbox"};
    auto result = flow::format::format_twice(
        sandbox, contexts, originals, runner, update, 2,
        [&](std::string_view text) { diagnostics += text; });
    expect(result.has_value());
    expect(updated);
    expect(eq(calls.load(), 4));
    expect(eq(diagnostics, std::string{"abab"}));
  };

  "snapshot captures bytes and detects changes"_test = [&] {
    auto const source = fixture / "snapshot-source";
    auto const destination = fixture / "snapshot-copy";
    fs::remove_all(source);
    fs::remove_all(destination);
    fs::create_directories(source / "include");
    fs::create_directories(destination);
    {
      std::ofstream out(source / "include" / "item.hpp", std::ios::binary);
      out.write("a\0b", 3);
    }
    flow::format::source_snapshot snapshot{source, destination};
    expect(snapshot.tree("include").has_value());
    expect(snapshot.verify().has_value());
    expect(eq(fs::file_size(destination / "include" / "item.hpp"),
              std::uintmax_t{3}));
    expect(!snapshot.replace({{"missing", "new"}}));
    expect(snapshot.replace({{"include/item.hpp", "formatted"}}).has_value());
    expect(snapshot.verify().has_value());
    std::ofstream{source / "include" / "added"} << "new";
    expect(!snapshot.verify());
    fs::remove(source / "include" / "added");
    expect(snapshot.verify().has_value());
    std::ofstream{source / "include" / "item.hpp"} << "changed";
    expect(!snapshot.verify());
  };

  "snapshot rejects symlinks and foreign paths"_test = [&] {
    auto const source = fixture / "snapshot-source2";
    auto const destination = fixture / "snapshot-copy2";
    fs::remove_all(source);
    fs::remove_all(destination);
    fs::create_directories(source / "include");
    fs::create_directories(destination);
    std::ofstream{source / "item"} << "original";
    fs::create_symlink(source / "item", source / "include" / "link");
    flow::format::source_snapshot snapshot{source, destination};
    expect(!snapshot.copy("../outside"));
    expect(!snapshot.tree("include"));
  };

  "indexed snapshot ignores missing or modified working files"_test = [&] {
    auto const source = fixture / "index-source";
    auto const destination = fixture / "index-copy";
    fs::remove_all(source);
    fs::remove_all(destination);
    fs::create_directories(source / "include");
    fs::create_directories(destination);
    std::ofstream{source / "include/item.hpp"} << "unstaged";
    flow::format::source_snapshot snapshot{source, destination};
    expect(snapshot.capture_index("include/item.hpp", "staged", false)
               .has_value());
    fs::remove(source / "include/item.hpp");
    expect(snapshot.copy("include/item.hpp").has_value());
    expect(snapshot.tree("include").has_value());

    auto contents = snapshot.content("include/item.hpp");

    expect(contents.has_value());
    if (contents)
      expect(eq(*contents, std::string_view{"staged"}));
    expect(snapshot.verify().has_value());
  };

  "compilation command splitting preserves quoted arguments"_test = [&] {
    auto parsed = flow::format::split_command(
        "g++ -DNAME='two words' \\\"quoted\\\" 'literal $HOME' \"x\\\\z\"");
    expect(parsed.has_value());
    if (parsed) {
      std::vector<std::string> const expected{
          "g++", "-DNAME=two words", "\"quoted\"", "literal $HOME", "x\\z"};
      expect(eq(parsed->size(), expected.size()));
      if (parsed->size() == expected.size())
        for (std::size_t i = 0; i < expected.size(); ++i)
          expect(eq(parsed->at(i), expected[i]));
    }
    expect(!flow::format::split_command("g++ 'unfinished"));
    expect(!flow::format::split_command(R"(g++ \)"));
  };

  "normalize compile command and reject unsafe arguments"_test = [&] {
    auto const source = fixture / "compile-source";
    auto const destination = fixture / "compile-copy";
    fs::remove_all(source);
    fs::remove_all(destination);
    fs::create_directories(source / "include");
    fs::create_directories(destination);
    std::ofstream{source / "unit.cpp"} << "int x;\n";
    std::ofstream{source / "include" / "item.hpp"} << "#pragma once\n";
    flow::format::source_snapshot snapshot{source, destination};
    flow::format::compile_entry entry{source,
                                      "unit.cpp",
                                      {"g++", "-I", "include", "-std=c++23",
                                       "-fstrict-aliasing", "-o", "obj/unit.o",
                                       "-c", "unit.cpp"}};
    auto normalized =
        flow::format::normalize_compile_entry(entry, snapshot, *manifest);
    expect(normalized.has_value());
    if (normalized) {
      expect(eq(normalized->directory, std::string{"/src"}));
      expect(eq(normalized->file, std::string{"/src/unit.cpp"}));
      expect(normalized->output.has_value());
      if (normalized->output)
        expect(eq(*normalized->output, std::string{"/src/obj/unit.o"}));
      expect(std::ranges::find(normalized->arguments, "/src/include") !=
             normalized->arguments.end());
      expect(std::ranges::find(normalized->arguments, "-fstrict-aliasing") !=
             normalized->arguments.end());
    }
    expect(snapshot.verify().has_value());
    entry.arguments.insert(entry.arguments.begin() + 1, "@response");
    expect(!flow::format::normalize_compile_entry(entry, snapshot, *manifest));
    entry.arguments.erase(entry.arguments.begin() + 1);
    fs::create_directory(fixture / "foreign-context");
    fs::create_directory_symlink(fixture / "foreign-context",
                                 source / "redirect");
    entry.arguments[2] = "redirect/../include";
    expect(!flow::format::normalize_compile_entry(entry, snapshot, *manifest));
  };

  "database loader selects unique commands and rejects ambiguity"_test = [&] {
    auto const source = fixture / "database-source";
    auto const destination = fixture / "database-copy";
    auto const destination2 = fixture / "database-copy2";
    fs::remove_all(source);
    fs::remove_all(destination);
    fs::remove_all(destination2);
    fs::create_directories(source / "build");
    fs::create_directories(destination);
    fs::create_directories(destination2);
    std::ofstream{source / "unit.cpp"} << "int x;\n";
    auto const write_db = [&](bool ambiguous) {
      std::ofstream out(source / "build" / "compile_commands.json");
      out << "[{\"directory\":" << std::quoted(source.string())
          << ",\"file\":\"unit.cpp\",\"arguments\":[\"g++\",\"-c\",\"unit."
             "cpp\"]}";
      if (ambiguous)
        out << ",{\"directory\":" << std::quoted(source.string())
            << ",\"file\":\"unit.cpp\",\"arguments\":[\"g++\",\"-DOTHER\",\"-"
               "c\",\"unit.cpp\"]}";
      out << "]";
    };
    write_db(false);
    flow::format::source_snapshot snapshot{source, destination};
    auto entries =
        flow::format::load_compile_databases({"build"}, snapshot, *manifest);
    expect(entries.has_value());
    if (entries)
      expect(eq(entries->size(), std::size_t{1}));
    expect(snapshot.verify().has_value());
    write_db(true);
    flow::format::source_snapshot snapshot2{source, destination2};
    auto ambiguous =
        flow::format::load_compile_databases({"build"}, snapshot2, *manifest);
    expect(!ambiguous);
    if (!ambiguous)
      expect(ambiguous.error().find("ambiguous compile command") !=
             std::string::npos);
    {
      std::ofstream out(source / "build/compile_commands.json");
      out << "[{\"directory\":" << std::quoted(source.string())
          << ",\"file\":\"unit.cpp\",\"arguments\":[\"g++\",\"-DOTHER\",\"-c\","
             "\"unit.cpp\"]},"
          << "{\"directory\":" << std::quoted(source.string())
          << ",\"file\":\"unit.cpp\",\"arguments\":[\"g++\",\"-c\",\"unit."
             "cpp\"]}]";
    }

    auto const destination3 = fixture / "database-copy3";
    fs::remove_all(destination3);
    fs::create_directories(destination3);
    flow::format::source_snapshot snapshot3{source, destination3};
    auto reversed =
        flow::format::load_compile_databases({"build"}, snapshot3, *manifest);
    expect(!reversed);
    if (!reversed)
      expect(reversed.error().find("ambiguous compile command") !=
             std::string::npos);
  };

  "context selection chooses strict translation-unit and language modes"_test =
      [&] {
        std::set<std::string> const known{"/src/tests/execution/execution.cpp",
                                          "/src/src/file.cpp"};
        auto known_context =
            flow::format::select_context("src/file.cpp", known, {}, {});
        expect(known_context.has_value());
        if (known_context)
          expect(!known_context->flags.has_value());
        auto mapped = flow::format::select_context(
            "include/flow/detail/split.hpp", known, {}, {});
        expect(mapped.has_value());
        if (mapped)
          expect(eq(mapped->options.at(1),
                    std::string{"/src/tests/execution/execution.cpp"}));
        auto c_header =
            flow::format::select_context("src/example.h", known, {}, {});
        expect(c_header.has_value());
        if (c_header && c_header->flags)
          expect(eq(c_header->flags->at(1), std::string{"c-header"}));
        auto cxx26 = flow::format::select_context(
            "tests/execution-v2/example.cpp", known, {}, {});
        expect(cxx26.has_value());
        if (cxx26 && cxx26->flags)
          expect(eq(cxx26->flags->at(2), std::string{"-std=c++26"}));
        expect(!flow::format::select_context("tests/compiler/consumer/main.cpp",
                                             known, {}, {}));
        expect(!flow::format::select_context("../foreign.cpp", known, {}, {}));
      };
  "legacy language contracts and header mappings"_test = [&] {
    std::set<std::string> const known{"/src/tests/execution/execution.cpp",
                                      "/src/private/api.cpp"};
    for (auto const &[path, flag] :
         {std::pair{"tests/execution-v2/consumer/mixed.cpp", "-std=c++23"},
          {"tests/execution-v2/consumer/legacy.cpp", "-std=c++23"},
          {"tests/execution-v2/profile-mix/mixed-23.cpp", "-std=c++23"},
          {"tests/execution-v2/profile-mix/mixed-26.cpp", "-std=c++26"},
          {"tests/execution-v2/profile.cpp", "-DEXPECT_CXX26"},
          {"include/flow/execution.hpp", "-std=c++26"},
          {"include/flow/execution/hosted.hpp", "-std=c++26"},
          {"include/flow/detail/execution/scheduler.hpp", "-std=c++26"},
          {"benchmarks/cpu-workloads/scheduler_reference.cpp",
           "-DFLOW_REFERENCE_VERSION=\"installed-package\""}}) {
      auto context = flow::format::select_context(path, known, {}, {});

      expect(context.has_value()) << path;
      if (context && context->flags)
        expect(std::ranges::find(*context->flags, flag) !=
               context->flags->end())
            << path;
      else
        expect(false) << path;
    }

    auto legacy = flow::format::select_context(
        "include/flow/detail/native-execution.hpp", known, {}, {});
    expect(legacy.has_value());
    if (legacy)
      expect(eq(legacy->options.at(1),
                std::string{"/src/tests/execution/execution.cpp"}));
    std::map<fs::path, fs::path> mapping{
        {"private/api.hpp", "private/api.cpp"}};
    auto mapped =
        flow::format::select_context("private/api.hpp", known, {}, mapping);
    expect(mapped.has_value());
    if (mapped)
      expect(eq(mapped->options.at(1), std::string{"/src/private/api.cpp"}));
    expect(!flow::format::select_context("private/api.hpp", {}, {}, mapping));
  };

  "perf fixture header uses its compile context"_test = [] {
    std::string const tu = "/src/benchmarks/perf-obs-02/affine_fixture.cpp";
    auto const path = "benchmarks/perf-obs-02/affine_fixture.hpp";
    auto const context = flow::format::select_context(path, {tu}, {}, {});

    expect(context.has_value());
    if (context) {
      expect(!context->flags.has_value());
      expect(eq(context->options.at(1), tu));
    }
    expect(!flow::format::select_context(path, {}, {}, {}));
  };

  "benchmark and test headers use their compile contexts"_test = [] {
    for (auto const &[path, tu] :
         {std::pair{"benchmarks/support/cli/measure.hpp",
                    "/src/benchmarks/support/cli/measure.cpp"},
          {"benchmarks/support/cli/io-cases.hpp",
           "/src/benchmarks/support/cli/io-cases.cpp"},
          {"benchmarks/support/cli/cpu-cases.hpp",
           "/src/benchmarks/support/cli/cpu-cases.cpp"},
          {"tests/execution-v2/domain-expressions/tests/trace-fixture.hpp",
           "/src/tests/execution-v2/domain-expressions/tests/"
           "public-domains.cpp"},
          {"tests/execution-v2/domain-expressions/shared-oracles/"
           "include/oracles/cases.hpp",
           "/src/tests/execution-v2/domain-expressions/shared-oracles/"
           "tests/probe.cpp"},
          {"tests/io/adaptive_cases.hpp", "/src/tests/io/uring_hybrid.cpp"},
          {"benchmarks/support/engines/include/flow_bench/engines.hpp",
           "/src/benchmarks/support/engines/engines.cpp"}}) {
      auto const context = flow::format::select_context(path, {tu}, {}, {});

      expect(context.has_value()) << path;
      if (context)
        expect(eq(context->options.at(1), std::string{tu}));
      expect(!flow::format::select_context(path, {}, {}, {}));
    }
  };

  "reject foreign compile inputs and response files"_test = [&] {
    auto const source = fixture / "foreign-input-source";
    auto const destination = fixture / "foreign-input-copy";
    auto const foreign = fixture / "foreign-input.hpp";
    fs::remove_all(source);
    fs::remove_all(destination);
    fs::create_directories(source / "build");
    fs::create_directories(destination);
    std::ofstream{source / "unit.cpp"} << "int x;\n";
    std::ofstream{foreign} << "#define VALUE 1\n";
    fs::create_symlink(foreign, source / "build/generated.hpp");
    flow::format::source_snapshot snapshot{source, destination};
    flow::format::compile_entry entry{
        source, foreign, {"g++", "-c", foreign.string()}};
    auto result =
        flow::format::normalize_compile_entry(entry, snapshot, *manifest);
    expect(!result);
    if (!result)
      expect(result.error().find("foreign compilation source") !=
             std::string::npos);
    entry.file = "unit.cpp";
    entry.arguments = {"g++", "-include", "build/generated.hpp", "-c",
                       "unit.cpp"};
    auto include =
        flow::format::normalize_compile_entry(entry, snapshot, *manifest);
    expect(!include);
    if (!include)
      expect(include.error().find("foreign compilation path") !=
             std::string::npos);
    entry.arguments = {"g++", "@build/args.rsp", "-c", "unit.cpp"};
    auto response =
        flow::format::normalize_compile_entry(entry, snapshot, *manifest);
    expect(!response);
    if (!response)
      expect(response.error().find(
                 "unsupported compilation argument: @build/args.rsp") !=
             std::string::npos);
  };

  "compilation databases select canonical output and order deterministically"_test =
      [&] {
        auto const source = fixture / "ordered-database-source";
        fs::remove_all(source);
        fs::create_directories(source / "build");
        fs::create_directories(source / "other");
        fs::create_directories(source / "tests/stop");
        std::ofstream{source / "tests/stop/constant-queries.cpp"} << "int x;\n";
        std::ofstream{source / "other.cpp"} << "int y;\n";
        auto write_db = [&](fs::path const &dir, bool reverse) {
          auto entry = [&](std::ostream &out, std::string const &file,
                           std::string const &standard,
                           std::string const &output) {
            out << "{\"directory\":" << std::quoted(source.string())
                << ",\"file\":" << std::quoted(file)
                << ",\"arguments\":[\"g++\","
                << std::quoted("-std=c++" + standard) << ",\"-o\","
                << std::quoted(output) << ",\"-c\"," << std::quoted(file)
                << "]}";
          };
          std::ofstream out(dir / "compile_commands.json");
          out << "[";
          if (reverse)
            entry(out, "other.cpp", "23", "build/other.o");
          else
            entry(out, "tests/stop/constant-queries.cpp", "26",
                  "build/tests/stop/CMakeFiles/"
                  "flow-stop-constant-queries-26.dir/constant-queries.cpp.o");
          out << ",";
          entry(out, "tests/stop/constant-queries.cpp", "23",
                "build/tests/stop/CMakeFiles/flow-stop-constant-queries-23.dir/"
                "constant-queries.cpp.o");
          out << ",";
          if (reverse)
            entry(out, "tests/stop/constant-queries.cpp", "26",
                  "build/tests/stop/CMakeFiles/"
                  "flow-stop-constant-queries-26.dir/constant-queries.cpp.o");
          else
            entry(out, "other.cpp", "23", "build/other.o");
          out << "]";
        };
        write_db(source / "build", false);
        write_db(source / "other", true);
        auto const copy1 = fixture / "ordered-database-copy1";
        auto const copy2 = fixture / "ordered-database-copy2";
        fs::remove_all(copy1);
        fs::remove_all(copy2);
        fs::create_directories(copy1);
        fs::create_directories(copy2);
        flow::format::source_snapshot snapshot1{source, copy1};
        flow::format::source_snapshot snapshot2{source, copy2};
        auto first = flow::format::load_compile_databases({"other", "build"},
                                                          snapshot1, *manifest);
        auto second = flow::format::load_compile_databases(
            {"build", "other"}, snapshot2, *manifest);
        expect(first.has_value());
        expect(second.has_value());
        if (first && second) {
          expect(eq(first->size(), std::size_t{2}));
          expect(eq(first->size(), second->size()));
          if (first->size() == second->size()) {
            for (std::size_t i = 0; i < first->size(); ++i) {
              expect(eq(first->at(i).file, second->at(i).file));
              expect(first->at(i).arguments == second->at(i).arguments);
            }
          }

          for (auto const &entry : *first)
            if (entry.file == "/src/tests/stop/constant-queries.cpp") {
              expect(std::ranges::find(entry.arguments, "-std=c++23") !=
                     entry.arguments.end());
              expect(std::ranges::find(entry.arguments, "-std=c++26") ==
                     entry.arguments.end());
            }
        }
      };
  "generated include snapshots retain bytes and detect mutation"_test = [&] {
    auto const source = fixture / "generated-snapshot-source";
    auto const destination = fixture / "generated-snapshot-copy";
    fs::remove_all(source);
    fs::remove_all(destination);
    fs::create_directories(source / "build");
    fs::create_directories(destination);
    std::ofstream{source / "unit.cpp"} << "int x;\n";
    std::ofstream{source / "build/generated.hpp"} << "#define VALUE 1\n";
    flow::format::source_snapshot snapshot{source, destination};
    flow::format::compile_entry entry{
        source, "unit.cpp", {"g++", "-I", "build", "-c", "unit.cpp"}};
    auto normalized =
        flow::format::normalize_compile_entry(entry, snapshot, *manifest);
    expect(normalized.has_value());
    std::ofstream{source / "build/generated.hpp"} << "#define VALUE 2\n";
    auto captured = snapshot.content("build/generated.hpp");

    expect(captured.has_value());
    if (captured)
      expect(eq(*captured, std::string_view{"#define VALUE 1\n"}));
    expect(!snapshot.verify());
  };

  "check stops before formatting on Git or target failures"_test = [&] {
    flow::format::check_options options{fixture,
                                        fixture,
                                        fixture / "formatter",
                                        {"build"},
                                        {"missing.cpp"},
                                        {},
                                        false,
                                        1,
                                        {},
                                        {},
                                        false};
    int runs = 0;
    flow::format::formatter_runner formatter =
        [&](auto,
            auto) -> std::expected<flow::format::process_output, std::string> {
      ++runs;

      return flow::format::process_output{};
    };
    flow::format::git_runner broken =
        [](auto, auto) -> std::expected<std::string, std::string> {
      return std::unexpected{"injected Git failure"};
    };
    expect(!flow::format::check_sources(options, broken, formatter));
    flow::format::git_runner listing =
        [](auto, auto) -> std::expected<std::string, std::string> {
      return std::string{"tracked.cpp\0", 12};
    };
    expect(!flow::format::check_sources(options, listing, formatter));
    expect(eq(runs, 0));
  };

  "hook context accepts only nonempty JSON strings"_test = [] {
    auto parsed =
        flow::format::parse_hook_context(R"(["build one","build two"])");
    expect(parsed.has_value());
    if (parsed)
      expect(eq(parsed->size(), std::size_t{2}));
    expect(!flow::format::parse_hook_context(R"(["",1])"));
    expect(!flow::format::parse_hook_context("{}"));
    expect(!flow::format::parse_hook_context(R"(["\u0000"])"));
  };
  auto publication_fixture = [&](std::string const &name, auto test) {
    auto const base = fixture / name;
    fs::remove_all(base);
    fs::create_directories(base / "source/include");
    fs::create_directories(base / "copy");
    std::ofstream{base / "source/include/a.cpp"} << "old-a";
    std::ofstream{base / "source/include/b.cpp"} << "old-b";
    flow::format::source_snapshot snapshot{base / "source", base / "copy"};
    expect(snapshot.tree("include").has_value());

    test(base, snapshot);
  };
  auto read = [](fs::path const &path) {
    std::ifstream input(path, std::ios::binary);

    return std::string{std::istreambuf_iterator<char>{input},
                       std::istreambuf_iterator<char>{}};
  };
  std::map<std::string, std::string> const publication_results{
      {"include/a.cpp", "new-a"}, {"include/b.cpp", "new-b"}};
  "publish replaces all sources and clears the journal"_test = [&] {
    publication_fixture("publish-success", [&](auto const &base,
                                               auto const &snapshot) {
      auto const permissions =
          fs::status(base / "source/include/a.cpp").permissions();
      auto result = flow::format::publish_sources(snapshot, publication_results,
                                                  base / "journal");
      expect(result.has_value());
      expect(eq(read(base / "source/include/a.cpp"), std::string{"new-a"}));
      expect(eq(read(base / "source/include/b.cpp"), std::string{"new-b"}));
      expect(fs::status(base / "source/include/a.cpp").permissions() ==
             permissions);
      expect(!fs::exists(base / "journal"));
    });
  };

  "publish rolls back a failed replacement"_test = [&] {
    publication_fixture("publish-rollback", [&](auto const &base,
                                                auto const &snapshot) {
      int calls = 0;
      flow::format::publish_hooks hooks;
      hooks.before_move =
          [&](auto const &, bool rollback) -> std::expected<void, std::string> {
        if (!rollback && ++calls == 2)
          return std::unexpected{"injected failure"};
        return {};
      };
      expect(!flow::format::publish_sources(snapshot, publication_results,
                                            base / "journal", hooks));
      expect(eq(read(base / "source/include/a.cpp"), std::string{"old-a"}));
      expect(eq(read(base / "source/include/b.cpp"), std::string{"old-b"}));
      expect(!fs::exists(base / "journal"));

      for (auto const &entry : fs::directory_iterator(base / "source/include"))
        expect(!entry.path().filename().string().starts_with(".flow-format-"));
    });
  };

  "publish retains recovery journal after rollback failure"_test = [&] {
    publication_fixture("publish-recovery", [&](auto const &base,
                                                auto const &snapshot) {
      int calls = 0;
      flow::format::publish_hooks hooks;
      hooks.before_move =
          [&](auto const &, bool rollback) -> std::expected<void, std::string> {
        if (rollback || ++calls == 2)
          return std::unexpected{"injected failure"};
        return {};
      };
      auto result = flow::format::publish_sources(snapshot, publication_results,
                                                  base / "journal", hooks);
      expect(!result);
      if (!result)
        expect(result.error().find("recovery required") != std::string::npos);
      expect(fs::exists(base / "journal"));
      expect(eq(read(base / "source/include/a.cpp"), std::string{"new-a"}));
    });
  };

  "publish rejects changed sources and existing journals"_test = [&] {
    publication_fixture("publish-changed", [&](auto const &base,
                                               auto const &snapshot) {
      std::ofstream{base / "source/include/a.cpp"} << "external";
      expect(!flow::format::publish_sources(snapshot, publication_results,
                                            base / "journal"));
      expect(eq(read(base / "source/include/a.cpp"), std::string{"external"}));
      expect(!fs::exists(base / "journal"));
    });
    publication_fixture("publish-existing", [&](auto const &base,
                                                auto const &snapshot) {
      std::ofstream{base / "journal"} << "preserve";
      expect(!flow::format::publish_sources(snapshot, publication_results,
                                            base / "journal"));
      expect(!flow::format::publish_sources(snapshot, {}, base / "journal"));
      expect(eq(read(base / "journal"), std::string{"preserve"}));
      expect(eq(read(base / "source/include/a.cpp"), std::string{"old-a"}));
    });
  };

  "publish rolls back on interruption"_test = [&] {
    publication_fixture(
        "publish-interrupted", [&](auto const &base, auto const &snapshot) {
          flow::format::publish_hooks hooks;
          hooks.interrupted = [] { return true; };
          expect(!flow::format::publish_sources(snapshot, publication_results,
                                                base / "journal", hooks));
          expect(eq(read(base / "source/include/a.cpp"), std::string{"old-a"}));
          expect(!fs::exists(base / "journal"));
        });
  };

  "publish rolls back an interruption after the last replacement"_test = [&] {
    publication_fixture("publish-late-interruption", [&](auto const &base,
                                                         auto const &snapshot) {
      bool interrupted = false;
      flow::format::publish_hooks hooks;
      hooks.interrupted = [&] { return interrupted; };
      hooks.before_move =
          [&](auto const &path,
              bool rollback) -> std::expected<void, std::string> {
        if (!rollback && path == "include/b.cpp")
          interrupted = true;
        return {};
      };
      expect(!flow::format::publish_sources(snapshot, publication_results,
                                            base / "journal", hooks));
      expect(eq(read(base / "source/include/a.cpp"), std::string{"old-a"}));
      expect(eq(read(base / "source/include/b.cpp"), std::string{"old-b"}));
      expect(!fs::exists(base / "journal"));
    });
  };

  "publish checks target again immediately before replacement"_test = [&] {
    publication_fixture("publish-race", [&](auto const &base,
                                            auto const &snapshot) {
      flow::format::publish_hooks hooks;
      hooks.before_move = [&](auto const &,
                              bool) -> std::expected<void, std::string> {
        std::ofstream{base / "source/include/a.cpp"} << "external";

        return {};
      };
      expect(!flow::format::publish_sources(snapshot, publication_results,
                                            base / "journal", hooks));
      expect(eq(read(base / "source/include/a.cpp"), std::string{"external"}));
      expect(!fs::exists(base / "journal"));
    });
  };
} catch (std::exception const &error) {
  std::cerr << error.what() << '\n';

  return 1;
}
