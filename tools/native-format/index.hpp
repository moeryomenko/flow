#pragma once

#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace flow::format {

// Parses one `git ls-files --stage -z` snapshot. Paths and object names are
// opaque byte strings. Unmerged entries, non-regular files, duplicate paths,
// and malformed records are errors; no working-tree content is consulted.
struct index_entry {
  std::string path;
  std::string object;
  bool executable;
};

// Parses NUL-delimited paths from a Git name-only result. Empty paths,
// duplicate paths, and an unterminated final record are errors.
[[nodiscard]] auto parse_paths(std::string_view bytes)
    -> std::expected<std::vector<std::string>, std::string>;

[[nodiscard]] auto parse_index(std::string_view bytes)
    -> std::expected<std::vector<index_entry>, std::string>;

// Selects exact paths from the snapshot before applying regular-file and
// conflict checks. Every requested path must occur exactly once.
[[nodiscard]] auto select_index(std::string_view bytes,
                                std::span<std::string const> paths)
    -> std::expected<std::vector<index_entry>, std::string>;

// Parses `git cat-file --batch` output in the order of the requested entries.
// Blob bytes may contain any value. Missing, mismatched, non-blob, truncated,
// malformed, and trailing data are errors.
[[nodiscard]] auto parse_blobs(std::string_view bytes,
                               std::span<index_entry const> entries)
    -> std::expected<std::vector<std::string>, std::string>;

} // namespace flow::format
