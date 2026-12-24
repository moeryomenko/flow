#pragma once

#include <expected>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace flow::format {

struct staged_file {
  std::string path;
  std::string contents;
  bool executable;
};

struct staged_snapshot {
  std::vector<staged_file> files;
  std::string index;
};

// The caller runs git directly, without a shell, in the intended repository.
// It must enforce output bounds, a timeout and process cleanup, and return an
// error for any failed command. Standard input and output are binary strings.
using git_runner = std::function<std::expected<std::string, std::string>(
    std::span<std::string const> arguments, std::string_view input)>;

// Collect changed C/C++ files and formatting configuration from index blobs.
// A second index and changed-path read detects ordinary concurrent changes;
// the caller must still coordinate access with Git while consuming results.
[[nodiscard]] auto read_staged(git_runner const &run)
    -> std::expected<std::vector<staged_file>, std::string>;

// Captures every tracked source and style blob so staged formatting sees a
// coherent index view even when unrelated working files are modified.
[[nodiscard]] auto read_staged_snapshot(git_runner const &run)
    -> std::expected<staged_snapshot, std::string>;

} // namespace flow::format
