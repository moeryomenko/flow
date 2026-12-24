#include "staged.hpp"

#include "index.hpp"

#include <array>
#include <cstddef>
#include <utility>

namespace flow::format {
namespace {

auto format_input(std::string const &path) -> bool {
  auto const slash = path.find_last_of('/');
  auto const name =
      std::string_view{path}.substr(slash == path.npos ? 0 : slash + 1);

  return path == "tools/format-toolchain.json" || name == ".clang-format" ||
         name == "_clang-format" || name == ".clang-wsl" ||
         name.ends_with(".c") || name.ends_with(".cpp") ||
         name.ends_with(".h") || name.ends_with(".hpp");
}
} // namespace

auto read_staged(git_runner const &run)
    -> std::expected<std::vector<staged_file>, std::string> {
  std::array diff{std::string{"diff"},     std::string{"--no-ext-diff"},
                  std::string{"--cached"}, std::string{"--name-only"},
                  std::string{"-z"},       std::string{"--diff-filter=ACMRT"},
                  std::string{"--"}};

  std::array index{std::string{"ls-files"}, std::string{"--stage"},
                   std::string{"-z"}};

  std::array batch{std::string{"cat-file"}, std::string{"--batch"}};

  auto const changed = run(diff, {});
  if (!changed)
    return std::unexpected{changed.error()};

  auto const snapshot = run(index, {});
  if (!snapshot)
    return std::unexpected{snapshot.error()};

  auto paths = parse_paths(*changed);
  if (!paths)
    return std::unexpected{paths.error()};

  std::vector<std::string> selected;

  for (auto const &path : *paths) {
    if (format_input(path))
      selected.push_back(path);
  }

  auto entries = select_index(*snapshot, selected);
  if (!entries)
    return std::unexpected{entries.error()};

  std::string request;
  for (auto const &entry : *entries)
    request += entry.object + "\n";

  auto const output = run(batch, request);
  if (!output)
    return std::unexpected{output.error()};

  auto blobs = parse_blobs(*output, *entries);
  if (!blobs)
    return std::unexpected{blobs.error()};

  auto const changed_after = run(diff, {});
  if (!changed_after)
    return std::unexpected{changed_after.error()};

  auto const snapshot_after = run(index, {});
  if (!snapshot_after)
    return std::unexpected{snapshot_after.error()};
  if (*changed_after != *changed || *snapshot_after != *snapshot)
    return std::unexpected{"index changed while reading staged files"};

  std::vector<staged_file> files;

  files.reserve(entries->size());
  for (std::size_t i = 0; i < entries->size(); ++i)
    files.push_back({std::move((*entries)[i].path), std::move((*blobs)[i]),
                     (*entries)[i].executable});

  return files;
}

auto read_staged_snapshot(git_runner const &run)
    -> std::expected<staged_snapshot, std::string> {
  std::array names{std::string{"ls-files"}, std::string{"-z"}};

  std::array index{std::string{"ls-files"}, std::string{"--stage"},
                   std::string{"-z"}};

  std::array batch{std::string{"cat-file"}, std::string{"--batch"}};

  auto const listing = run(names, {});
  if (!listing)
    return std::unexpected{listing.error()};

  auto const recorded = run(index, {});
  if (!recorded)
    return std::unexpected{recorded.error()};

  auto paths = parse_paths(*listing);
  if (!paths)
    return std::unexpected{paths.error()};

  std::vector<std::string> selected;

  for (auto const &path : *paths)
    if (format_input(path))
      selected.push_back(path);

  auto entries = select_index(*recorded, selected);
  if (!entries)
    return std::unexpected{entries.error()};

  std::string request;
  for (auto const &entry : *entries)
    request += entry.object + "\n";

  auto output = run(batch, request);
  if (!output)
    return std::unexpected{output.error()};

  auto blobs = parse_blobs(*output, *entries);
  if (!blobs)
    return std::unexpected{blobs.error()};

  auto names_after = run(names, {});
  if (!names_after)
    return std::unexpected{names_after.error()};

  auto after = run(index, {});
  if (!after)
    return std::unexpected{after.error()};
  if (*after != *recorded || *names_after != *listing)
    return std::unexpected{"index changed while reading staged snapshot"};

  staged_snapshot result;

  result.index = *recorded;

  result.files.reserve(entries->size());
  for (std::size_t i = 0; i < entries->size(); ++i)
    result.files.push_back({std::move((*entries)[i].path),
                            std::move((*blobs)[i]), (*entries)[i].executable});

  return result;
}

} // namespace flow::format
