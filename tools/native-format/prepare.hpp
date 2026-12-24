#pragma once

#include <expected>
#include <filesystem>
#include <functional>
#include <span>
#include <string>

namespace flow::format {

using command_runner = std::function<std::expected<std::string, std::string>(
    std::span<std::string const> arguments)>;

// Configures the checked-in format preset and builds its recipe contexts.
// The runner owns timeout, interruption, output limits, and process cleanup.
[[nodiscard]] auto prepare(std::filesystem::path const &root, int jobs,
                           std::filesystem::path const &clang_dir,
                           command_runner const &run)
    -> std::expected<void, std::string>;

} // namespace flow::format
