#pragma once

#include <chrono>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>

namespace flow::format {

struct process_output {
  std::string output;
  std::string diagnostics;
};

// Runs an explicit argv without a shell, with binary input and bounded output.
// The executable is resolved by the process helper; callers select a trusted
// environment and private scratch directory.
[[nodiscard]] auto
run_command(std::span<std::string const> command,
            std::filesystem::path const &scratch, std::string_view input,
            std::chrono::milliseconds timeout, std::size_t output_limit,
            bool (*interrupted)() noexcept)
    -> std::expected<process_output, std::string>;

// Linux adapter for the shared process helper. Temporary data is created under
// scratch; callers must provide a private, trusted directory and coordinate
// index access across collection and use. Errors include interruption,
// timeout, output limits, process failure, and filesystem failures.
[[nodiscard]] auto
run_git(std::filesystem::path const &repository,
        std::span<std::string const> arguments,
        std::filesystem::path const &scratch, std::string_view input,
        std::chrono::milliseconds timeout, std::size_t output_limit,
        bool (*interrupted)() noexcept)
    -> std::expected<std::string, std::string>;

} // namespace flow::format
