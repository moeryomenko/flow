#pragma once

#include "format-pass.hpp"
#include "publish.hpp"
#include "staged.hpp"

#include <cstddef>
#include <expected>
#include <filesystem>
#include <functional>
#include <map>
#include <span>
#include <string>
#include <vector>

namespace flow::format {

struct check_options {
  std::filesystem::path root;
  std::filesystem::path scratch;
  std::filesystem::path formatter;
  std::vector<std::filesystem::path> build_directories;
  std::vector<std::filesystem::path> paths;
  std::map<std::filesystem::path, std::filesystem::path> header_tus;
  bool staged = false;
  std::size_t jobs = 2;
  std::function<void(std::string_view)> diagnostics;
  std::optional<std::filesystem::path> recipe_include;
  bool allow_wsl_only = false;
};

struct check_result {
  std::size_t checked;
  std::vector<std::string> dirty;
};

// The caller holds the shared worktree lock, checks the recovery journal and
// provides bounded, interruptible process runners. Returns changed paths.
[[nodiscard]] auto check_sources(check_options const &options,
                                 git_runner const &git,
                                 formatter_runner const &run)
    -> std::expected<check_result, std::string>;

[[nodiscard]] auto
write_sources(check_options const &options, git_runner const &git,
              formatter_runner const &run, std::filesystem::path const &journal,
              publish_hooks const &hooks = {})
    -> std::expected<check_result, std::string>;

} // namespace flow::format
