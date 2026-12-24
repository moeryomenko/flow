#include "check.hpp"
#include "git-process.hpp"
#include "hook-context.hpp"
#include "index.hpp"
#include "prepare.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <csignal>
#include <cstddef>
#include <cstdlib>
#include <exception>
#include <expected>
#include <fcntl.h>
#include <filesystem>
#include <iostream>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <sys/file.h>
#include <system_error>
#include <thread>
#include <unistd.h>
#include <utility>
#include <vector>

namespace {

static_assert(std::atomic<std::sig_atomic_t>::is_always_lock_free);
std::atomic<std::sig_atomic_t> interrupted{0};

extern "C" void on_signal(int) {
  interrupted.store(1, std::memory_order_relaxed);
}

auto is_interrupted() noexcept -> bool {
  return interrupted.load(std::memory_order_relaxed) != 0;
}

auto positive_int(std::string_view text) -> int {
  int value = 0;

  auto const result =
      std::from_chars(text.data(), text.data() + text.size(), value);
  if (result.ec != std::errc{} || result.ptr != text.data() + text.size() ||
      value < 1)
    return 0;

  return value;
}

class lock_file {
public:
  explicit lock_file(int fd) noexcept : fd_(fd) {}
  lock_file(lock_file const &) = delete;
  lock_file &operator=(lock_file const &) = delete;
  ~lock_file() {
    if (fd_ >= 0)
      close(fd_);
  }
  [[nodiscard]] auto get() const noexcept -> int { return fd_; }

private:
  int fd_;
};

auto create_scratch(std::filesystem::path const &source)
    -> std::expected<std::filesystem::path, std::string> {
  auto current = source;
  for (auto part : {"build", "format", ".native-process"}) {
    current /= part;

    std::error_code error;

    auto const status = std::filesystem::symlink_status(current, error);
    if (error == std::errc::no_such_file_or_directory)
      error.clear();
    if (error)
      return std::unexpected{"inspect scratch directory: " + error.message()};

    if (std::filesystem::is_symlink(status))
      return std::unexpected{"symlinked scratch directory: " +
                             current.string()};
    if (!std::filesystem::exists(status)) {
      std::filesystem::create_directory(current, error);
      if (error)
        return std::unexpected{"create scratch directory: " + error.message()};
    } else if (!std::filesystem::is_directory(status)) {
      return std::unexpected{"scratch path is not a directory: " +
                             current.string()};
    }

    auto const resolved = std::filesystem::canonical(current, error);
    if (error || resolved != current)
      return std::unexpected{"invalid scratch directory: " + current.string()};
  }

  return current;
}

} // namespace

int main(int argc, char **argv) try {
  if (argc < 2 || std::string_view{argv[1]} == "--help") {
    std::cout
        << "usage: flow-native-format prepare --clang-dir DIR [--jobs N] "
           "[--timeout SECONDS] [--root DIR]\n"
           "       flow-native-format {check,write,staged-check} --formatter "
           "FILE "
           "[--build-dir DIR] "
           "[--header-tu HEADER=SOURCE] [--recipe-include DIR] "
           "[--allow-wsl-only] [--jobs N] [--timeout SECONDS] [--root "
           "DIR] [PATH "
           "...]\n";

    return argc < 2 ? 2 : 0;
  }

  bool const preparing = std::string_view{argv[1]} == "prepare";
  bool const hook = std::string_view{argv[1]} == "hook";
  bool const staged = std::string_view{argv[1]} == "staged-check" || hook;
  bool const checking = std::string_view{argv[1]} == "check" || staged;
  bool const writing = std::string_view{argv[1]} == "write";

  bool const formatting = checking || writing;
  if (!preparing && !formatting) {
    std::cerr << "format: available native commands are prepare, check, write "
                 "and staged-check\n";

    return 2;
  }

  std::filesystem::path root = std::filesystem::current_path();

  std::filesystem::path clang;

  std::filesystem::path formatter;

  std::vector<std::filesystem::path> build_directories;

  std::vector<std::filesystem::path> paths;

  std::map<std::filesystem::path, std::filesystem::path> header_tus;
  auto add_mapping = [&](std::string_view value) {
    auto const separator = value.find('=');

    return separator != std::string_view::npos && separator != 0 &&
           separator + 1 != value.size() &&
           header_tus
               .emplace(std::string{value.substr(0, separator)},
                        std::string{value.substr(separator + 1)})
               .second;
  };

  int jobs = 2;

  int timeout = 600;

  std::optional<std::filesystem::path> recipe_include;

  bool allow_wsl_only = false;

  bool positional = false;

  for (int i = 2; i < argc; ++i) {
    std::string_view option{argv[i]};
    if (formatting && !positional && option == "--") {
      positional = true;
      continue;
    }
    if (formatting && (positional || !option.starts_with('-'))) {
      if (staged) {
        std::cerr << "format: staged-check does not accept paths\n";

        return 2;
      }

      std::filesystem::path path{option};
      if (std::ranges::find(path, std::filesystem::path{".."}) != path.end()) {
        std::cerr << "format: invalid formatting path\n";

        return 2;
      }

      paths.push_back(path.lexically_normal());

      continue;
    }
    if (option == "--allow-wsl-only" && formatting && !staged) {
      allow_wsl_only = true;
      continue;
    }
    if (i + 1 >= argc) {
      std::cerr << "format: missing option value for " << option << '\n';

      return 2;
    }

    std::string_view value{argv[++i]};
    if (option == "--root")
      root = value;
    else if (option == "--clang-dir" && preparing)
      clang = value;
    else if (option == "--jobs")
      jobs = positive_int(value);
    else if (option == "--timeout")
      timeout = positive_int(value);
    else if (option == "--formatter" && formatting)
      formatter = value;
    else if (option == "--recipe-include" && formatting && !staged)
      recipe_include = std::filesystem::path{value};
    else if (option == "--build-dir" && formatting)
      build_directories.emplace_back(value);
    else if (option == "--header-tu" && formatting) {
      if (!add_mapping(value)) {
        std::cerr << "format: invalid header translation unit mapping\n";

        return 2;
      }
    } else {
      std::cerr << "format: unsupported option " << option << '\n';

      return 2;
    }
  }

  if (jobs == 0 || timeout == 0 || (preparing && clang.empty()) ||
      (formatting && !staged && formatter.empty())) {
    if (preparing)
      std::cerr << "format: --clang-dir is required; --jobs and --timeout must "
                   "be positive\n";
    else
      std::cerr << "format: --formatter is required; --jobs and --timeout must "
                   "be positive\n";

    return 2;
  }

  std::error_code error;

  auto const source = std::filesystem::canonical(root, error);
  if (error ||
      !std::filesystem::is_regular_file(source / "CMakeLists.txt", error) ||
      error) {
    std::cerr << "format: invalid project root\n";

    return 2;
  }

  std::filesystem::path clang_path;
  if (preparing) {
    clang_path = std::filesystem::canonical(clang, error);
    if (error ||
        !std::filesystem::is_regular_file(clang_path / "ClangConfig.cmake",
                                          error) ||
        error) {
      std::cerr << "format: ClangConfig.cmake missing from " << clang << '\n';

      return 2;
    }
  } else if (!staged) {
    formatter = std::filesystem::canonical(formatter, error);
    if (error || !std::filesystem::is_regular_file(formatter, error) || error) {
      std::cerr << "format: formatter is unavailable\n";

      return 2;
    }
  }

  if (formatting && !staged && build_directories.empty())
    build_directories.emplace_back("build/format");

  auto const scratch_result = create_scratch(source);
  if (!scratch_result) {
    std::cerr << "format: " << scratch_result.error() << '\n';

    return 2;
  }

  auto const &scratch = *scratch_result;
  if (std::signal(SIGINT, on_signal) == SIG_ERR ||
      std::signal(SIGTERM, on_signal) == SIG_ERR) {
    std::cerr << "format: could not install signal handlers\n";

    return 2;
  }

  std::array top_args{std::string{"rev-parse"}, std::string{"--show-toplevel"}};

  auto top = flow::format::run_git(source, top_args, scratch, {},
                                   std::chrono::seconds{timeout},
                                   std::size_t{1024} * 1024, is_interrupted);
  if (!top) {
    std::cerr << "format: cannot resolve worktree root: " << top.error()
              << '\n';

    return 2;
  }
  if (top->empty() || top->back() != '\n' ||
      top->find('\0') != std::string::npos) {
    std::cerr << "format: invalid worktree root result\n";

    return 2;
  }

  top->pop_back();

  auto const git_root = std::filesystem::canonical(*top, error);
  if (error || git_root != source) {
    std::cerr << "format: project root is not the Git worktree root\n";

    return 2;
  }

  std::array git_args{std::string{"rev-parse"},
                      std::string{"--absolute-git-dir"}};

  auto git_dir = flow::format::run_git(
      source, git_args, scratch, {}, std::chrono::seconds{timeout},
      std::size_t{1024} * 1024, is_interrupted);
  if (!git_dir) {
    std::cerr << "format: cannot resolve worktree Git directory: "
              << git_dir.error() << '\n';

    return 2;
  }
  if (git_dir->empty() || git_dir->back() != '\n' ||
      git_dir->find('\0') != std::string::npos) {
    std::cerr << "format: cannot resolve worktree Git directory\n";

    return 2;
  }

  git_dir->pop_back();

  std::filesystem::path const metadata{*git_dir};
  if (!metadata.is_absolute() ||
      !std::filesystem::is_directory(metadata, error) || error) {
    std::cerr << "format: invalid worktree Git directory\n";

    return 2;
  }

  auto const lock_path = metadata / "sched-flow-format.lock";
  lock_file const lock{
      open(lock_path.c_str(), O_CREAT | O_RDWR | O_CLOEXEC | O_NOFOLLOW, 0600)};
  if (lock.get() < 0) {
    std::cerr << "format: cannot open worktree lock\n";

    return 2;
  }

  auto const deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds{timeout};
  while (flock(lock.get(), LOCK_EX | LOCK_NB) != 0) {
    if (errno != EWOULDBLOCK && errno != EAGAIN && errno != EINTR) {
      std::cerr << "format: cannot acquire worktree lock\n";

      return 2;
    }

    if (is_interrupted() || std::chrono::steady_clock::now() >= deadline) {
      std::cerr << "format: worktree lock interrupted or timed out\n";

      return 2;
    }

    std::this_thread::sleep_for(std::chrono::milliseconds{10});
  }

  auto const recovery = metadata / "sched-flow-format.recovery.json";

  auto const recovery_exists = std::filesystem::exists(recovery, error);
  if (error || recovery_exists) {
    std::cerr << "format: interrupted publication requires recovery: "
              << recovery << '\n';

    return 2;
  }

  if (formatting) {
    flow::format::git_runner git = [&](auto args, auto input) {
      return flow::format::run_git(
          source, args, scratch, input, std::chrono::seconds{timeout},
          std::size_t{64} * 1024 * 1024, is_interrupted);
    };

    std::optional<std::string> hook_diff;

    std::array diff{std::string{"diff"},     std::string{"--no-ext-diff"},
                    std::string{"--cached"}, std::string{"--name-only"},
                    std::string{"-z"},       std::string{"--diff-filter=ACMRT"},
                    std::string{"--"}};
    if (hook) {
      auto changed = git(diff, {});
      if (!changed) {
        std::cerr << "format: " << changed.error() << '\n';

        return 2;
      }

      hook_diff = std::move(*changed);
    }

    auto verify_hook_diff = [&] {
      if (!hook)
        return true;

      auto changed = git(diff, {});
      if (!changed || *changed != *hook_diff) {
        std::cerr << "format: staged paths changed during hook check\n";

        return false;
      }

      return true;
    };
    if (staged) {
      auto changed = flow::format::read_staged(git);
      if (!changed) {
        std::cerr << "format: " << changed.error() << '\n';

        return 2;
      }

      bool has_sources = false;

      for (auto const &file : *changed) {
        auto const suffix = std::filesystem::path{file.path}.extension();
        if (suffix == ".c" || suffix == ".cpp" || suffix == ".h" ||
            suffix == ".hpp")
          has_sources = true;
      }

      if (!has_sources) {
        if (!verify_hook_diff())
          return 2;

        if (!hook)
          std::cout << "check (strict): 0 C/C++ files\n";

        return 0;
      }

      for (auto const *name :
           {"SCHED_FLOW_FORMAT_BUILD_DIRS", "SCHED_FLOW_FORMAT_HEADER_TUS"}) {
        auto const *raw = std::getenv(name);
        if (!raw)
          continue;

        auto values = flow::format::parse_hook_context(raw);
        if (!values) {
          std::cerr << "format: " << name << ": " << values.error() << '\n';

          return 2;
        }
        for (auto const &value : *values) {
          if (std::string_view{name} == "SCHED_FLOW_FORMAT_BUILD_DIRS")
            build_directories.emplace_back(value);
          else if (!add_mapping(value)) {
            std::cerr << "format: invalid header translation unit mapping\n";

            return 2;
          }
        }
      }

      if (build_directories.empty())
        build_directories.emplace_back("build/format");

      if (formatter.empty()) {
        if (auto const *environment = std::getenv("SCHED_FLOW_FORMATTER"))
          formatter = environment;
      }
      if (formatter.empty()) {
        std::array config{std::string{"config"}, std::string{"--path"},
                          std::string{"--get"},
                          std::string{"schedflow.formatter"}};

        auto configured = git(config, {});
        if (configured && !configured->empty() && configured->back() == '\n') {
          configured->pop_back();
          formatter = *configured;
        }
      }
      if (formatter.empty()) {
        std::cerr
            << "format: set schedflow.formatter to the pinned formatter path\n";

        return 2;
      }

      formatter = std::filesystem::canonical(formatter, error);
      if (error || !std::filesystem::is_regular_file(formatter, error) ||
          error) {
        std::cerr << "format: formatter is unavailable\n";

        return 2;
      }
    }

    flow::format::formatter_runner format = [&](auto args, auto input) {
      auto result = flow::format::run_command(
          args, scratch, input, std::chrono::seconds{timeout},
          std::size_t{64} * 1024 * 1024, is_interrupted);

      return result;
    };

    flow::format::check_options options{
        source,
        scratch,
        formatter,
        build_directories,
        paths,
        header_tus,
        staged,
        static_cast<std::size_t>(jobs),
        [](std::string_view text) { std::cerr << text; },
        recipe_include,
        allow_wsl_only};

    flow::format::publish_hooks hooks;

    hooks.interrupted = is_interrupted;

    auto result = checking ? flow::format::check_sources(options, git, format)
                           : flow::format::write_sources(options, git, format,
                                                         recovery, hooks);
    if (!result) {
      std::cerr << "format: " << result.error() << '\n';

      return 2;
    }
    if (checking) {
      for (auto const &path : result->dirty)
        std::cerr << path << ": formatting changes required\n";
      if (!result->dirty.empty())
        return 1;
    }

    if (!verify_hook_diff())
      return 2;

    std::cout << (checking ? "check" : "write")
              << (allow_wsl_only ? " (local fallback enabled): "
                                 : " (strict): ")
              << result->checked << " C/C++ files\n";
    std::cout.flush();

    return 0;
  }

  flow::format::command_runner runner =
      [&](auto args) -> std::expected<std::string, std::string> {
    auto result = flow::format::run_command(
        args, scratch, {}, std::chrono::seconds{timeout},
        std::size_t{64} * 1024 * 1024, is_interrupted);
    if (!result)
      return std::unexpected{result.error()};

    std::cout << result->output;
    std::cerr << result->diagnostics;

    return std::move(result->output);
  };

  auto result = flow::format::prepare(source, jobs, clang_path, runner);
  if (!result) {
    std::cerr << "format: " << result.error() << '\n';

    return 2;
  }

  return 0;
} catch (std::exception const &error) {
  std::cerr << "format: " << error.what() << '\n';

  return 2;
} catch (...) {
  std::cerr << "format: unknown error\n";

  return 2;
}
