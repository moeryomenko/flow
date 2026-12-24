#include "compile-database.hpp"
#include "command-line.hpp"

#include <nlohmann/json.hpp>

#include <map>
#include <set>
#include <utility>

namespace flow::format {
namespace {
namespace fs = std::filesystem;
using json = nlohmann::json;
using command = std::pair<std::string, std::vector<std::string>>;

auto parse_entry(json const &data)
    -> std::expected<compile_entry, std::string> {
  try {
    compile_entry result;

    result.directory = data.at("directory").get<std::string>();
    result.file = data.at("file").get<std::string>();

    std::optional<std::vector<std::string>> command_args;

    if (data.contains("command")) {
      auto split = split_command(data.at("command").get<std::string>());
      if (!split)
        return std::unexpected{split.error()};

      command_args = std::move(*split);
    }

    if (data.contains("arguments")) {
      result.arguments = data.at("arguments").get<std::vector<std::string>>();
      if (command_args && *command_args != result.arguments)
        return std::unexpected{"conflicting command and arguments fields"};
    } else if (command_args)
      result.arguments = std::move(*command_args);
    else
      return std::unexpected{"missing compilation arguments"};

    return result;
  } catch (json::exception const &error) {
    return std::unexpected{"invalid compilation entry: " +
                           std::string{error.what()}};
  }
}

auto selected_output(std::string const &file) -> std::string_view {
  static const std::map<std::string, std::string> selected{
      {"/src/tests/execution-v2/profile-dso/main.cpp",
       "/tests/execution-v2/CMakeFiles/flow-profile-dso-test.dir/profile-dso/"
       "main.cpp.o"},
      {"/src/src/execution/profile-guard.cpp",
       "/src/execution/CMakeFiles/flow-execution.dir/profile-guard.cpp.o"},
      {"/src/tests/execution-v2/let-incomplete.cpp",
       "/tests/execution-v2/CMakeFiles/flow-execution-let-incomplete.dir/"
       "let-incomplete.cpp.o"},
      {"/src/tests/execution-v2/profile-mix/mixed-26.cpp",
       "/tests/execution-v2/CMakeFiles/flow-execution-mix-26.dir/profile-mix/"
       "mixed-26.cpp.o"},
      {"/src/tests/stop/constant-queries.cpp",
       "/tests/stop/CMakeFiles/flow-stop-constant-queries-23.dir/"
       "constant-queries.cpp.o"},
      {"/src/tests/consumer/erased-allocation.cpp",
       "/tests/CMakeFiles/flow-erased-test.dir/consumer/"
       "erased-allocation.cpp.o"}};
  auto const found = selected.find(file);

  return found == selected.end() ? std::string_view{} : found->second;
}
} // namespace

auto load_compile_databases(std::vector<fs::path> const &directories,
                            source_snapshot &snapshot,
                            runtime_manifest const &manifest)
    -> std::expected<std::vector<normalized_entry>, std::string> {
  std::map<std::string, std::set<command>> candidates;

  std::map<std::string, std::set<command>> selected;

  std::set<std::string> errors;

  std::set<fs::path> unique(directories.begin(), directories.end());
  if (unique.empty())
    return std::unexpected{"no compilation databases"};
  for (auto const &dir : unique) {
    auto const raw = snapshot.root() / dir;

    auto absolute = raw.lexically_normal();
    if (absolute != absolute.root_path() && absolute.filename().empty())
      absolute = absolute.parent_path();

    auto const relative = absolute.lexically_relative(snapshot.root());
    if (relative.empty() || relative.is_absolute() ||
        *relative.begin() == "..") {
      errors.insert("foreign database directory: " + dir.string());
      continue;
    }

    std::error_code error;
    if (fs::canonical(raw, error) != absolute || error) {
      errors.insert("symlinked database directory: " + dir.string());
      continue;
    }

    auto made = snapshot.directory(relative);
    if (!made) {
      errors.insert(made.error());
      continue;
    }

    auto const database_path = relative / "compile_commands.json";

    auto captured = snapshot.copy(database_path);
    if (!captured) {
      errors.insert(captured.error());
      continue;
    }

    auto bytes = snapshot.content(database_path);
    if (!bytes) {
      errors.insert(bytes.error());
      continue;
    }

    json data = json::parse(bytes->begin(), bytes->end(), nullptr, false);
    if (data.is_discarded() || !data.is_array() || data.empty()) {
      errors.insert("empty or invalid compilation database: " + dir.string());
      continue;
    }
    for (auto const &item : data) {
      auto parsed = parse_entry(item);
      if (!parsed) {
        errors.insert(parsed.error());
        continue;
      }

      auto normalized = normalize_compile_entry(*parsed, snapshot, manifest);
      if (!normalized) {
        errors.insert(normalized.error());
        continue;
      }

      command key{normalized->directory, normalized->arguments};
      candidates[normalized->file].insert(key);

      auto const suffix = selected_output(normalized->file);
      if (suffix.empty() ||
          (normalized->output && normalized->output->ends_with(suffix)))
        selected[normalized->file].insert(std::move(key));
    }
  }

  for (auto const &[file, choices] : candidates) {
    if (!selected.contains(file)) {
      if (choices.size() == 1)
        selected[file] = choices;
      else
        errors.insert("canonical compile command missing: " + file);
    }
  }

  for (auto const &[file, choices] : selected)
    if (choices.size() != 1)
      errors.insert("ambiguous compile command: " + file);

  if (!errors.empty()) {
    std::string joined;
    for (auto const &error : errors) {
      if (!joined.empty())
        joined += '\n';

      joined += error;
    }

    return std::unexpected{std::move(joined)};
  }

  std::vector<normalized_entry> result;

  for (auto const &[file, choices] : selected) {
    auto const &[directory, arguments] = *choices.begin();
    result.push_back({file, directory, arguments, std::nullopt});
  }

  return result;
}

} // namespace flow::format
