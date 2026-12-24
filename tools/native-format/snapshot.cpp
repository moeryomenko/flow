#include "snapshot.hpp"

#include <algorithm>
#include <fcntl.h>
#include <fstream>
#include <stdexcept>
#include <sys/stat.h>
#include <utility>

namespace flow::format {
namespace {
namespace fs = std::filesystem;
constexpr std::size_t file_limit = std::size_t{64} * 1024 * 1024;
constexpr std::size_t total_limit = std::size_t{1024} * 1024 * 1024;
constexpr std::size_t entry_limit = 100000;

auto inside(fs::path const &path, fs::path const &root) -> bool {
  auto relative = path.lexically_relative(root);

  return !relative.empty() && !relative.is_absolute() &&
         *relative.begin() != "..";
}

auto resolve(fs::path const &root, fs::path const &relative)
    -> std::expected<fs::path, std::string> {
  if (relative.empty() || relative.is_absolute() ||
      relative.native().find('\0') != std::string::npos ||
      relative.lexically_normal() != relative || *relative.begin() == "..")
    return std::unexpected{"unsafe snapshot path: " + relative.string()};

  auto const input =
      relative == "." ? root : (root / relative).lexically_normal();

  std::error_code error;

  auto actual = fs::canonical(input, error);
  if (error || actual != input || !inside(actual, root))
    return std::unexpected{"foreign or symlinked snapshot path: " +
                           input.string()};

  return actual;
}

auto read_file(fs::path const &path)
    -> std::expected<std::string, std::string> {
  std::ifstream input(path, std::ios::binary);
  if (!input)
    return std::unexpected{"cannot read snapshot input: " + path.string()};

  std::string bytes;

  char block[65536];
  while (input) {
    input.read(block, sizeof(block));

    auto const count = static_cast<std::size_t>(input.gcount());
    if (count > file_limit - bytes.size())
      return std::unexpected{"snapshot input exceeds size limit: " +
                             path.string()};

    bytes.append(block, count);
  }
  if (!input.eof())
    return std::unexpected{"cannot read snapshot input: " + path.string()};

  return bytes;
}

auto entries(fs::path const &path)
    -> std::expected<std::vector<std::string>, std::string> {
  std::error_code error;

  fs::directory_iterator it(path, error), end;
  if (error)
    return std::unexpected{"cannot read snapshot directory: " + path.string()};

  std::vector<std::string> result;

  for (; it != end; it.increment(error)) {
    if (error)
      return std::unexpected{"cannot read snapshot directory: " +
                             path.string()};

    if (result.size() >= entry_limit)
      return std::unexpected{"snapshot directory exceeds entry limit: " +
                             path.string()};

    result.push_back(it->path().filename().string());
  }
  if (error)
    return std::unexpected{"cannot read snapshot directory: " + path.string()};

  std::ranges::sort(result);

  return result;
}
} // namespace

source_snapshot::source_snapshot(fs::path root, fs::path destination)
    : root_(std::move(root)), destination_(std::move(destination)) {
  if (!root_.is_absolute() || !destination_.is_absolute() ||
      fs::canonical(root_) != root_ ||
      fs::canonical(destination_) != destination_ || !fs::is_directory(root_) ||
      !fs::is_directory(destination_) || !fs::is_empty(destination_) ||
      root_ == destination_)
    throw std::invalid_argument{
        "snapshot directories must be distinct canonical directories"};
}

auto source_snapshot::copy(fs::path const &relative)
    -> std::expected<void, std::string> {
  if (is_index(relative))
    return {};

  auto path = resolve(root_, relative);
  if (!path)
    return std::unexpected{path.error()};

  if (files_.contains(relative))
    return {};
  if (files_.size() >= entry_limit)
    return std::unexpected{"snapshot exceeds file limit"};

  std::error_code error;

  auto const status = fs::status(*path, error);
  if (error || !fs::is_regular_file(status))
    return std::unexpected{"snapshot input is not a regular file: " +
                           path->string()};

  auto bytes = read_file(*path);
  if (!bytes)
    return std::unexpected{bytes.error()};
  if (bytes->size() > total_limit - total_bytes_)
    return std::unexpected{"snapshot exceeds byte limit"};

  auto target = destination_ / relative;

  fs::create_directories(target.parent_path(), error);
  if (error)
    return std::unexpected{"cannot create snapshot directory: " +
                           error.message()};

  std::ofstream out(target, std::ios::binary | std::ios::trunc);
  if (!out ||
      !out.write(bytes->data(), static_cast<std::streamsize>(bytes->size())))
    return std::unexpected{"cannot write snapshot file: " + target.string()};

  out.close();
  if (!out)
    return std::unexpected{"cannot finish snapshot file: " + target.string()};

  timespec const epoch[2]{{0, 0}, {0, 0}};
  if (utimensat(AT_FDCWD, target.c_str(), epoch, 0) != 0)
    return std::unexpected{"cannot set snapshot timestamp: " + target.string()};
  total_bytes_ += bytes->size();
  files_.emplace(relative, file_state{status.permissions(), std::move(*bytes)});

  return {};
}

auto source_snapshot::is_index(fs::path const &relative) const -> bool {
  auto const found = files_.find(relative);

  return found != files_.end() && found->second.index;
}

auto source_snapshot::capture_index(fs::path const &relative,
                                    std::string_view bytes, bool executable)
    -> std::expected<void, std::string> {
  if (relative.empty() || relative == "." || relative.is_absolute() ||
      relative.native().find('\0') != std::string::npos ||
      relative.lexically_normal() != relative || *relative.begin() == ".." ||
      files_.contains(relative))
    return std::unexpected{"invalid staged snapshot path: " +
                           relative.string()};
  if (files_.size() >= entry_limit || bytes.size() > file_limit ||
      bytes.size() > total_limit - total_bytes_)
    return std::unexpected{"staged snapshot exceeds limits"};

  auto const target = destination_ / relative;

  std::error_code error;

  fs::create_directories(target.parent_path(), error);
  if (error)
    return std::unexpected{"cannot create staged snapshot directory: " +
                           error.message()};

  std::ofstream out(target, std::ios::binary | std::ios::trunc);
  if (!out ||
      !out.write(bytes.data(), static_cast<std::streamsize>(bytes.size())))
    return std::unexpected{"cannot write staged snapshot file: " +
                           target.string()};

  out.close();
  if (!out)
    return std::unexpected{"cannot finish staged snapshot file: " +
                           target.string()};

  timespec const epoch[2]{{0, 0}, {0, 0}};
  if (utimensat(AT_FDCWD, target.c_str(), epoch, 0) != 0)
    return std::unexpected{"cannot set staged snapshot timestamp: " +
                           target.string()};
  auto mode = fs::perms::owner_read | fs::perms::owner_write |
              fs::perms::group_read | fs::perms::others_read;
  if (executable)
    mode |=
        fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec;

  total_bytes_ += bytes.size();
  files_.emplace(relative, file_state{mode, std::string{bytes}, true});

  return {};
}

auto source_snapshot::directory(fs::path const &relative)
    -> std::expected<void, std::string> {
  auto path = resolve(root_, relative);
  if (!path)
    return std::unexpected{path.error()};

  std::error_code error;
  if (!fs::is_directory(*path, error) || error)
    return std::unexpected{"snapshot input is not a directory: " +
                           path->string()};

  fs::create_directories(destination_ / relative, error);
  if (error)
    return std::unexpected{"cannot create snapshot directory: " +
                           error.message()};

  return {};
}

auto source_snapshot::tree(fs::path const &relative)
    -> std::expected<void, std::string> {
  auto path = resolve(root_, relative);
  if (!path)
    return std::unexpected{path.error()};
  if (inside(destination_, *path))
    return std::unexpected{"snapshot destination inside input directory"};

  if (directories_.contains(relative))
    return {};
  if (directories_.size() >= entry_limit)
    return std::unexpected{"snapshot exceeds directory limit"};

  std::error_code error;
  if (!fs::is_directory(*path, error) || error)
    return std::unexpected{"snapshot input is not a directory: " +
                           path->string()};

  auto names = entries(*path);
  if (!names)
    return std::unexpected{names.error()};

  fs::create_directories(destination_ / relative, error);
  if (error)
    return std::unexpected{"cannot create snapshot directory: " +
                           error.message()};

  for (auto const &name : *names) {
    auto child = relative / name;
    if (is_index(child))
      continue;

    auto const status = fs::symlink_status(root_ / child, error);
    if (error || fs::is_symlink(status))
      return std::unexpected{"symlinked snapshot input: " + child.string()};

    auto result = fs::is_directory(status) ? tree(child) : copy(child);
    if (!result)
      return result;
  }

  directories_.emplace(relative, *names);

  return {};
}

auto source_snapshot::replace(std::map<fs::path, std::string> const &files)
    -> std::expected<void, std::string> {
  std::size_t total = 0;

  for (auto const &[path, bytes] : files) {
    if (!files_.contains(path))
      return std::unexpected{"snapshot replacement not captured: " +
                             path.string()};

    if (bytes.size() > file_limit || bytes.size() > total_limit - total)
      return std::unexpected{"snapshot replacement exceeds byte limit"};

    total += bytes.size();
  }

  for (auto const &[path, bytes] : files) {
    auto const target = destination_ / path;

    std::ofstream out(target, std::ios::binary | std::ios::trunc);
    if (!out ||
        !out.write(bytes.data(), static_cast<std::streamsize>(bytes.size())))
      return std::unexpected{"cannot replace snapshot file: " +
                             target.string()};

    out.close();
    if (!out)
      return std::unexpected{"cannot finish snapshot replacement: " +
                             target.string()};

    timespec const epoch[2]{{0, 0}, {0, 0}};
    if (utimensat(AT_FDCWD, target.c_str(), epoch, 0) != 0)
      return std::unexpected{"cannot set snapshot timestamp: " +
                             target.string()};
  }

  return {};
}

auto source_snapshot::content(fs::path const &relative) const
    -> std::expected<std::string_view, std::string> {
  auto const found = files_.find(relative);
  if (found == files_.end())
    return std::unexpected{"snapshot input not captured: " + relative.string()};

  return std::string_view{found->second.bytes};
}

auto source_snapshot::permissions(fs::path const &relative) const
    -> std::expected<fs::perms, std::string> {
  auto const found = files_.find(relative);
  if (found == files_.end())
    return std::unexpected{"snapshot input not captured: " + relative.string()};

  return found->second.permissions;
}

auto source_snapshot::verify(std::set<fs::path> const &allowed) const
    -> std::expected<void, std::string> {
  for (auto const &[relative, expected] : directories_) {
    auto path = resolve(root_, relative);
    if (!path)
      return std::unexpected{path.error()};

    auto actual = entries(*path);
    if (actual) {
      std::erase_if(*actual, [&](auto const &name) {
        return allowed.contains(relative / name);
      });
    }
    if (!actual || *actual != expected)
      return std::unexpected{"snapshot directory changed: " +
                             relative.string()};
  }

  for (auto const &[relative, expected] : files_) {
    if (expected.index)
      continue;

    auto path = resolve(root_, relative);
    if (!path)
      return std::unexpected{path.error()};

    std::error_code error;

    auto const status = fs::status(*path, error);
    if (error || !fs::is_regular_file(status) ||
        status.permissions() != expected.permissions)
      return std::unexpected{"snapshot input changed: " + relative.string()};

    auto actual = read_file(*path);
    if (!actual || *actual != expected.bytes)
      return std::unexpected{"snapshot input changed: " + relative.string()};
  }

  return {};
}

} // namespace flow::format
