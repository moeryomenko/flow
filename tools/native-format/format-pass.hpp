#pragma once

#include "git-process.hpp"

#include <cstddef>
#include <expected>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace flow::format {

struct source_context {
  std::vector<std::string> options;
  std::optional<std::vector<std::string>> flags;
};

using formatter_runner =
    std::function<std::expected<process_output, std::string>(
        std::span<std::string const>, std::string_view)>;
using snapshot_update = std::function<std::expected<void, std::string>(
    std::map<std::string, std::string> const &)>;

// Every first-pass result is installed together before the second pass. The
// caller owns snapshot isolation and must discard it after any failure. The
// runner must be safe to invoke concurrently when jobs exceeds one. Diagnostics
// are delivered on the caller thread in path order after each pass.
[[nodiscard]] auto
format_twice(std::span<std::string const> sandbox,
             std::map<std::string, source_context> const &contexts,
             std::map<std::string, std::string> const &originals,
             formatter_runner const &run, snapshot_update const &update,
             std::size_t jobs = 2,
             std::function<void(std::string_view)> const &diagnostics = {},
             bool allow_wsl_only = false)
    -> std::expected<std::map<std::string, std::string>, std::string>;

} // namespace flow::format
