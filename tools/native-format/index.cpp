#include "index.hpp"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <set>
#include <system_error>
#include <utility>

namespace flow::format {

auto parse_paths(std::string_view bytes)
    -> std::expected<std::vector<std::string>, std::string> {
  std::vector<std::string> paths;

  std::set<std::string> seen;

  while (!bytes.empty()) {
    auto const end = bytes.find('\0');
    if (end == bytes.npos) {
      return std::unexpected{"unterminated path record"};
    }

    std::string path{bytes.substr(0, end)};
    bytes.remove_prefix(end + 1);

    if (path.empty() || !seen.insert(path).second) {
      return std::unexpected{"empty or duplicate path"};
    }

    paths.push_back(std::move(path));
  }

  return paths;
}

auto parse_index(std::string_view bytes)
    -> std::expected<std::vector<index_entry>, std::string> {
  std::vector<index_entry> entries;

  std::set<std::string> paths;

  while (!bytes.empty()) {
    auto const end = bytes.find('\0');
    if (end == bytes.npos) {
      return std::unexpected{"unterminated index record"};
    }

    auto const record = bytes.substr(0, end);
    bytes.remove_prefix(end + 1);

    auto const tab = record.find('\t');
    auto const first = record.find(' ');

    auto const second =
        first == record.npos ? record.npos : record.find(' ', first + 1);
    if (tab == record.npos || first == record.npos || second == record.npos ||
        second >= tab || tab + 1 == record.size()) {
      return std::unexpected{"malformed index record"};
    }

    auto const mode = record.substr(0, first);
    auto const object = record.substr(first + 1, second - first - 1);

    auto const stage = record.substr(second + 1, tab - second - 1);
    if ((mode != "100644" && mode != "100755") || stage != "0") {
      return std::unexpected{"index entry is not a merged regular file"};
    }

    if ((object.size() != 40 && object.size() != 64) ||
        !std::ranges::all_of(object, [](char c) {
          return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
        })) {
      return std::unexpected{"invalid index object name"};
    }

    std::string path{record.substr(tab + 1)};
    if (!paths.insert(path).second) {
      return std::unexpected{"duplicate index path"};
    }

    entries.push_back({std::move(path), std::string{object}, mode == "100755"});
  }

  return entries;
}

auto select_index(std::string_view bytes, std::span<std::string const> paths)
    -> std::expected<std::vector<index_entry>, std::string> {
  std::set<std::string_view> remaining;
  for (auto const &path : paths) {
    if (path.empty() || !remaining.insert(path).second) {
      return std::unexpected{"empty or duplicate selected path"};
    }
  }

  auto const requested = remaining;

  std::string selected;

  while (!bytes.empty()) {
    auto const end = bytes.find('\0');
    if (end == bytes.npos) {
      return std::unexpected{"unterminated index record"};
    }

    auto const record = bytes.substr(0, end);
    bytes.remove_prefix(end + 1);

    auto const tab = record.find('\t');
    if (tab == record.npos || tab + 1 == record.size()) {
      return std::unexpected{"malformed index record"};
    }

    auto const path = record.substr(tab + 1);
    if (requested.contains(path)) {
      selected.append(record);
      selected.push_back('\0');

      remaining.erase(path);
    }
  }

  if (!remaining.empty()) {
    return std::unexpected{"selected path missing from index"};
  }

  return parse_index(selected);
}

auto parse_blobs(std::string_view bytes, std::span<index_entry const> entries)
    -> std::expected<std::vector<std::string>, std::string> {
  std::vector<std::string> blobs;

  for (auto const &entry : entries) {
    auto const newline = bytes.find('\n');
    if (newline == bytes.npos) {
      return std::unexpected{"missing blob header"};
    }

    auto const header = bytes.substr(0, newline);
    bytes.remove_prefix(newline + 1);

    auto const prefix = entry.object + " blob ";
    if (!header.starts_with(prefix)) {
      return std::unexpected{"unexpected blob header"};
    }

    auto const size_text = header.substr(prefix.size());

    std::size_t size{};

    auto const parsed = std::from_chars(
        size_text.data(), size_text.data() + size_text.size(), size);
    if (size_text.empty() || parsed.ec != std::errc{} ||
        parsed.ptr != size_text.data() + size_text.size()) {
      return std::unexpected{"invalid blob size"};
    }

    if (size >= bytes.size() || bytes[size] != '\n') {
      return std::unexpected{"truncated blob"};
    }

    blobs.emplace_back(bytes.substr(0, size));
    bytes.remove_prefix(size + 1);
  }

  if (!bytes.empty()) {
    return std::unexpected{"trailing blob data"};
  }

  return blobs;
}

} // namespace flow::format
