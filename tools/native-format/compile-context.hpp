#pragma once

#include "runtime.hpp"
#include "snapshot.hpp"

#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace flow::format {

struct compile_entry {
  std::filesystem::path directory;
  std::filesystem::path file;
  std::vector<std::string> arguments;
};

struct normalized_entry {
  std::string file;
  std::string directory;
  std::vector<std::string> arguments;
  std::optional<std::string> output;
};

// Validates one explicit argv and snapshots all project-local inputs.
[[nodiscard]] auto normalize_compile_entry(compile_entry const &entry,
                                           source_snapshot &snapshot,
                                           runtime_manifest const &manifest)
    -> std::expected<normalized_entry, std::string>;

} // namespace flow::format
