#include "publish.hpp"

#include <nlohmann/json.hpp>

#include <array>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <pthread.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include <vector>

namespace flow::format {
namespace {
namespace fs = std::filesystem;

struct file_descriptor {
  int value = -1;
  file_descriptor(file_descriptor const &) = delete;
  file_descriptor &operator=(file_descriptor const &) = delete;
  explicit file_descriptor(int fd) noexcept : value(fd) {}
  ~file_descriptor() {
    if (value >= 0)
      close(value);
  }
};

class temporary_files {
public:
  ~temporary_files() {
    if (!preserve_)
      for (auto const &path : paths_) {
        std::error_code ignored;
        fs::remove(path, ignored);
      }
  }
  void add(fs::path path) { paths_.push_back(std::move(path)); }
  void preserve() noexcept { preserve_ = true; }

private:
  std::vector<fs::path> paths_;
  bool preserve_ = false;
};

auto stage_file(fs::path const &target, std::string_view bytes,
                fs::perms permissions, temporary_files &cleanup)
    -> std::expected<fs::path, std::string> {
  auto pattern = (target.parent_path() / ".sched-flow-format-XXXXXX").string();
  std::vector<char> name(pattern.begin(), pattern.end());
  name.push_back('\0');
  file_descriptor fd{mkstemp(name.data())};

  if (fd.value < 0)
    return std::unexpected{"cannot create staged formatter file: " +
                           target.string()};

  fs::path temp{name.data()};
  cleanup.add(temp);
  if (fcntl(fd.value, F_SETFD, FD_CLOEXEC) != 0)
    return std::unexpected{"cannot set staged formatter file mode: " +
                           temp.string()};
  while (!bytes.empty()) {
    auto const written = write(fd.value, bytes.data(), bytes.size());
    if (written < 0 && errno == EINTR)
      continue;
    if (written <= 0)
      return std::unexpected{"cannot write staged formatter file: " +
                             temp.string()};

    bytes.remove_prefix(static_cast<std::size_t>(written));
  }

  if (fchmod(fd.value, static_cast<mode_t>(permissions) & 07777U) != 0 ||
      fsync(fd.value) != 0)
    return std::unexpected{"cannot sync staged formatter file: " +
                           temp.string()};

  return temp;
}

auto matches(fs::path const &path, std::string_view bytes,
             fs::perms permissions) -> std::expected<void, std::string> {
  file_descriptor fd{open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW)};
  struct stat before{};
  if (fd.value < 0 || fstat(fd.value, &before) != 0 ||
      !S_ISREG(before.st_mode) ||
      (before.st_mode & 07777U) != (static_cast<mode_t>(permissions) & 07777U))
    return std::unexpected{"formatting source changed: " + path.string()};
  std::array<char, 65536> buffer{};

  for (;;) {
    auto const count = read(fd.value, buffer.data(), buffer.size());
    if (count < 0 && errno == EINTR)
      continue;
    if (count < 0)
      return std::unexpected{"cannot read formatting source: " + path.string()};
    if (count == 0)
      break;

    auto const amount = static_cast<std::size_t>(count);
    if (amount > bytes.size() ||
        std::string_view{buffer.data(), amount} != bytes.substr(0, amount))
      return std::unexpected{"formatting source changed: " + path.string()};

    bytes.remove_prefix(amount);
  }
  struct stat after{};

  struct stat named{};
  if (!bytes.empty() || fstat(fd.value, &after) != 0 ||
      before.st_dev != after.st_dev || before.st_ino != after.st_ino ||
      before.st_mode != after.st_mode || before.st_size != after.st_size ||
      lstat(path.c_str(), &named) != 0 || named.st_dev != after.st_dev ||
      named.st_ino != after.st_ino)
    return std::unexpected{"formatting source changed: " + path.string()};

  return {};
}

auto sync_directory(fs::path const &directory)
    -> std::expected<void, std::string> {
  file_descriptor fd{
      open(directory.c_str(), O_RDONLY | O_CLOEXEC | O_DIRECTORY | O_NOFOLLOW)};
  if (fd.value < 0 || fsync(fd.value) != 0)
    return std::unexpected{"cannot sync formatter directory: " +
                           directory.string()};

  return {};
}

struct staged_change {
  fs::path relative;
  fs::path target;
  fs::path staged;
  fs::path backup;
  fs::perms permissions;
  std::string const *formatted;
};

auto allowed_move(publish_hooks const &hooks, fs::path const &path,
                  bool rollback) -> std::expected<void, std::string> {
  try {
    if (!rollback && hooks.interrupted && hooks.interrupted())
      return std::unexpected{"formatter publication interrupted"};
    if (hooks.before_move)
      return hooks.before_move(path, rollback);

    return {};
  } catch (...) {
    return std::unexpected{"formatter publication callback failed"};
  }
}

auto check_interrupted(publish_hooks const &hooks)
    -> std::expected<void, std::string> {
  try {
    if (hooks.interrupted && hooks.interrupted())
      return std::unexpected{"formatter publication interrupted"};

    return {};
  } catch (...) {
    return std::unexpected{"formatter publication callback failed"};
  }
}

auto move_file(fs::path const &from, fs::path const &to, bool &renamed)
    -> std::expected<void, std::string> {
  sigset_t blocked{}, previous{};
  sigemptyset(&blocked);
  sigaddset(&blocked, SIGINT);
  sigaddset(&blocked, SIGTERM);
  if (pthread_sigmask(SIG_BLOCK, &blocked, &previous) != 0)
    return std::unexpected{"cannot block publication signals"};
  int const result = rename(from.c_str(), to.c_str());
  int const saved = errno;
  renamed = result == 0;
  int const unblocked = pthread_sigmask(SIG_SETMASK, &previous, nullptr);
  if (result != 0)
    return std::unexpected{
        "cannot replace formatting source: " +
        std::error_code(saved, std::generic_category()).message()};

  if (unblocked != 0)
    return std::unexpected{"cannot restore publication signal mask"};

  return {};
}
} // namespace

auto publish_sources(source_snapshot const &snapshot,
                     std::map<std::string, std::string> const &results,
                     fs::path const &journal, publish_hooks const &hooks)
    -> std::expected<void, std::string> {
  if (!journal.is_absolute())
    return std::unexpected{"invalid formatter recovery journal path"};

  struct stat existing{};
  if (lstat(journal.c_str(), &existing) == 0)
    return std::unexpected{"formatter recovery journal already exists: " +
                           journal.string()};
  if (errno != ENOENT)
    return std::unexpected{"cannot inspect formatter recovery journal: " +
                           journal.string()};
  temporary_files cleanup;

  std::vector<staged_change> changes;

  std::set<fs::path> allowed;

  for (auto const &[name, value] : results) {
    auto active = check_interrupted(hooks);
    if (!active)
      return active;

    fs::path const relative{name};
    auto original = snapshot.content(relative);
    auto mode = snapshot.permissions(relative);

    if (!original)
      return std::unexpected{original.error()};

    if (!mode)
      return std::unexpected{mode.error()};

    if (*original == value)
      continue;

    auto const target = snapshot.root() / relative;

    auto staged = stage_file(target, value, *mode, cleanup);
    if (!staged)
      return std::unexpected{staged.error()};

    auto backup = stage_file(target, *original, *mode, cleanup);
    if (!backup)
      return std::unexpected{backup.error()};

    allowed.insert(staged->lexically_relative(snapshot.root()));
    allowed.insert(backup->lexically_relative(snapshot.root()));
    changes.push_back({relative, target, *staged, *backup, *mode, &value});
  }

  auto verified = snapshot.verify(allowed);
  if (!verified)
    return std::unexpected{verified.error()};

  if (changes.empty())
    return {};

  std::set<fs::path> target_directories;
  for (auto const &change : changes)
    target_directories.insert(change.target.parent_path());

  for (auto const &directory : target_directories) {
    auto synced = sync_directory(directory);
    if (!synced)
      return synced;
  }

  nlohmann::json record = nlohmann::json::array();
  for (auto const &change : changes)
    record.push_back({{"source", change.target.string()},
                      {"staged", change.staged.string()},
                      {"original", change.backup.string()}});

  auto marker =
      stage_file(journal, record.dump(2),
                 fs::perms::owner_read | fs::perms::owner_write, cleanup);
  if (!marker)
    return std::unexpected{marker.error()};
  if (link(marker->c_str(), journal.c_str()) != 0)
    return std::unexpected{
        "cannot create formatter recovery journal: " +
        std::error_code(errno, std::generic_category()).message()};
  auto journal_synced = sync_directory(journal.parent_path());
  if (!journal_synced) {
    cleanup.preserve();

    return std::unexpected{journal_synced.error() +
                           "; recovery required: " + journal.string()};
  }

  std::size_t published = 0;

  std::string failure;

  for (auto const &change : changes) {
    auto original = snapshot.content(change.relative);

    auto allowed_result = allowed_move(hooks, change.relative, false);
    if (!allowed_result) {
      failure = allowed_result.error();
      break;
    }

    auto unchanged = matches(change.target, *original, change.permissions);
    if (!unchanged) {
      failure = unchanged.error();
      break;
    }

    bool renamed = false;

    auto moved = move_file(change.staged, change.target, renamed);
    if (renamed)
      ++published;

    if (!moved) {
      failure = moved.error();
      break;
    }

    auto synced = sync_directory(change.target.parent_path());
    if (!synced) {
      failure = synced.error();
      break;
    }

    auto active = check_interrupted(hooks);
    if (!active) {
      failure = active.error();
      break;
    }
  }

  if (!failure.empty()) {
    bool rollback_ok = true;

    while (published > 0) {
      auto const &change = changes[--published];

      auto permitted = allowed_move(hooks, change.relative, true);
      auto unchanged =
          matches(change.target, *change.formatted, change.permissions);

      bool renamed = false;
      if (!unchanged || !permitted ||
          !move_file(change.backup, change.target, renamed) ||
          !sync_directory(change.target.parent_path()))
        rollback_ok = false;
    }

    if (!rollback_ok || unlink(journal.c_str()) != 0) {
      cleanup.preserve();

      return std::unexpected{failure +
                             "; recovery required: " + journal.string()};
    }

    auto synced = sync_directory(journal.parent_path());
    if (!synced) {
      link(marker->c_str(), journal.c_str());

      cleanup.preserve();

      return std::unexpected{
          failure + "; recovery metadata sync failed: " + marker->string()};
    }

    return std::unexpected{failure};
  }

  if (unlink(journal.c_str()) != 0) {
    cleanup.preserve();

    return std::unexpected{"cannot remove formatter recovery journal: " +
                           journal.string()};
  }

  auto synced = sync_directory(journal.parent_path());
  if (!synced) {
    link(marker->c_str(), journal.c_str());

    cleanup.preserve();

    return std::unexpected{"recovery metadata sync failed: " +
                           marker->string()};
  }

  return {};
}

} // namespace flow::format
