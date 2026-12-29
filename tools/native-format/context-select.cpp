#include "context-select.hpp"

#include <algorithm>
#include <array>
#include <string_view>

namespace flow::format {
namespace {
namespace fs = std::filesystem;
using namespace std::literals;

auto under(fs::path const &path, fs::path const &root) -> bool {
  auto relative = path.lexically_relative(root);

  return !relative.empty() && !relative.is_absolute() &&
         *relative.begin() != "..";
}

template <std::size_t N>
auto has(std::array<std::string_view, N> const &items, std::string_view value)
    -> bool {
  return std::ranges::find(items, value) != items.end();
}
} // namespace

auto select_context(fs::path const &path, std::set<std::string> const &known,
                    std::optional<std::string> const &recipe,
                    std::map<fs::path, fs::path> const &header_tus)
    -> std::expected<source_context, std::string> {
  if (path.empty() || path == "." || path.is_absolute() ||
      path.native().find('\0') != std::string::npos ||
      path.lexically_normal() != path || *path.begin() == "..")
    return std::unexpected{"invalid formatting path: " + path.string()};

  auto const file = (fs::path{"/src"} / path).string();

  if (auto mapping = header_tus.find(path); mapping != header_tus.end()) {
    auto tu = (fs::path{"/src"} / mapping->second).string();
    if (!known.contains(tu))
      return std::unexpected{path.string() +
                             ": translation unit missing: " + tu};

    return source_context{{"--tu", std::move(tu)}, std::nullopt};
  }

  if (known.contains(file))
    return source_context{{}, std::nullopt};

  constexpr std::array sibling_headers{
      "benchmarks/perf-obs-02/affine_fixture.hpp"sv,
      "benchmarks/support/cli/measure.hpp"sv,
      "benchmarks/support/cli/io-cases.hpp"sv,
      "benchmarks/support/cli/cpu-cases.hpp"sv,
      "benchmarks/support/profiling/child_process.hpp"sv,
      "benchmarks/support/profiling/counters.hpp"sv,
      "benchmarks/support/profiling/record.hpp"sv,
      "benchmarks/support/reporter/src/report.hpp"sv,
      "tests/native-evidence/verify.hpp"sv,
  };
  if (has(sibling_headers, path.generic_string())) {
    auto sibling = path;
    sibling.replace_extension(".cpp");

    auto const tu = (fs::path{"/src"} / sibling).string();
    if (!known.contains(tu))
      return std::unexpected{path.string() +
                             ": canonical translation unit missing: " + tu};

    return source_context{{"--tu", tu}, std::nullopt};
  }

  std::map<fs::path, fs::path> const header_contexts{
      {"tests/execution-v2/domain-expressions/tests/trace-fixture.hpp",
       "tests/execution-v2/domain-expressions/tests/public-domains.cpp"},
      {"tests/execution-v2/domain-expressions/shared-oracles/"
       "include/oracles/cases.hpp",
       "tests/execution-v2/domain-expressions/shared-oracles/"
       "tests/probe.cpp"},
      {"tests/io/adaptive_cases.hpp", "tests/io/uring_hybrid.cpp"},
      {"benchmarks/support/engines/include/flow_bench/engines.hpp",
       "benchmarks/support/engines/engines.cpp"}};
  if (auto mapping = header_contexts.find(path);
      mapping != header_contexts.end()) {
    auto const tu = (fs::path{"/src"} / mapping->second).string();
    if (!known.contains(tu))
      return std::unexpected{path.string() +
                             ": canonical translation unit missing: " + tu};

    return source_context{{"--tu", tu}, std::nullopt};
  }

  constexpr std::array execution_headers{
      "dependent-operations"sv,    "execution-transitions"sv, "fan-in"sv,
      "inline-senders"sv,          "normalization"sv,         "split"sv,
      "static-operation-storage"sv};
  if (path == "include/flow/detail/native-execution.hpp" ||
      (path.parent_path() == "include/flow/detail" &&
       has(execution_headers, path.stem().string()))) {
    std::string const tu = "/src/tests/execution/execution.cpp";
    if (!known.contains(tu))
      return std::unexpected{path.string() +
                             ": canonical translation unit missing: " + tu};

    return source_context{{"--tu", tu}, std::nullopt};
  }

  if (path.extension() == ".c" || path.extension() == ".h")
    return source_context{{},
                          std::vector<std::string>{
                              "-x", path.extension() == ".h" ? "c-header" : "c",
                              "-std=gnu17", "-I/src/include"}};

  auto const text = path.generic_string();

  constexpr std::array execution_paths{
      "include/flow/execution.hpp"sv, "examples/execution.cpp"sv,
      "examples/pipe.cpp"sv,          "examples/scheduling.cpp"sv,
      "examples/managed.cpp"sv,       "examples/hosted.cpp"sv,
      "src/execution/constexpr.cpp"sv};

  bool use26 =
      has(execution_paths, text) ||
      under(path, "include/flow/detail/execution") ||
      under(path, "include/flow/execution") ||
      (under(path, "tests/execution-v2") && path.filename() != "cpu-gate.cpp" &&
       path.filename() != "legacy.cpp");
  if (text == "tests/execution-v2/consumer/mixed.cpp" ||
      text == "tests/execution-v2/profile-mix/mixed-23.cpp")
    use26 = false;

  std::vector<std::string> flags{
      "-x", path.extension() == ".hpp" ? "c++-header" : "c++",
      use26 ? "-std=c++26" : "-std=c++23", "-I/src/include",
      "-I/src/build/format/include"};
  if (text == "tests/execution-v2/profile.cpp")
    flags.emplace_back("-DEXPECT_CXX26");

  bool consumer = false;

  for (auto const &part : path)
    if (part == "consumer")
      consumer = true;

  if (!consumer) {
    for (auto const *dir :
         {"src/control", "src/cpu/admission", "src/cpu/kernels",
          "src/cpu/workers", "src/io", "src/io/files", "src/io/uring",
          "src/net", "src/runtime"})
      flags.push_back("-I/src/" + std::string{dir});
  }

  flags.emplace_back("-I/src/build/format/tests/uring-fixture");
  if (text == "tests/io/uring_batch.cpp" ||
      text == "tests/io/uring_bundle_native.cpp") {
    flags.emplace_back("-I/src/build/format-ut/include");
  }
  if (text == "include/flow/ext/scope.hpp" ||
      text == "include/flow/detail/scope-spawn.hpp") {
    flags.erase(flags.begin(), flags.begin() + 2);

    return source_context{{"--tu", "/src/tests/consumer/scope.cpp"},
                          std::move(flags)};
  }
  if (text == "benchmarks/perf-obs-02/affine.cpp" ||
      text == "benchmarks/perf-obs-02/batch.hpp" ||
      text == "benchmarks/perf-obs-02/observer_test.cpp")
    flags.emplace_back("-DPERF_OBS_02_RUNTIME_COUNTERS");
  if (text == "benchmarks/cpu-workloads/scheduler_reference.cpp")
    flags.emplace_back("-DFLOW_REFERENCE_VERSION=\"installed-package\"");
  if (text.starts_with("tests/static/") ||
      text == "tests/consumer/static-child-operations.cpp" ||
      text == "tests/consumer/static-queue.cpp" ||
      text == "tests/graph/consumer/main.cpp")
    flags.emplace_back("-fno-exceptions");
  if (text == "tests/compiler/consumer/main.cpp") {
    if (!recipe)
      return std::unexpected{text + ": generated recipe plans missing"};

    flags.push_back("-I" + *recipe);
  }

  return source_context{{}, std::move(flags)};
}

} // namespace flow::format
