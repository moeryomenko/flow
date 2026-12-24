#pragma once

#include "runtime.hpp"

#include <expected>
#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <vector>

namespace flow::format {

using sandbox_runner = std::function<std::expected<std::string, std::string>(
    std::span<std::string const>)>;

// The runtime and source snapshot must remain stable and owned by the caller.
[[nodiscard]] auto sandbox_command(std::filesystem::path const &runtime,
                                   std::filesystem::path const &sources,
                                   std::filesystem::path const &database,
                                   std::filesystem::path const &directory)
    -> std::expected<std::vector<std::string>, std::string>;

// Runs the version probe through the same sandbox used for formatting.
[[nodiscard]] auto verify_formatter_version(std::span<std::string const> base,
                                            runtime_manifest const &manifest,
                                            sandbox_runner const &run)
    -> std::expected<void, std::string>;

} // namespace flow::format
