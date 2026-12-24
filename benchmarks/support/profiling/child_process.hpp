#pragma once

#include <chrono>
#include <csignal>
#include <expected>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <sys/types.h>

namespace flow::bench::profiling {

// Installs a process-wide handler for a single foreground CLI operation.
class interrupt_scope {
public:
  interrupt_scope() = default;
  interrupt_scope(const interrupt_scope &) = delete;
  interrupt_scope &operator=(const interrupt_scope &) = delete;
  ~interrupt_scope();

  [[nodiscard]] bool install() noexcept;
  [[nodiscard]] static bool interrupted() noexcept;

private:
  struct sigaction previous_{};
  bool installed_ = false;
};

struct child_status {
  int exit_code;
  int signal;

  [[nodiscard]] bool success() const noexcept {
    return exit_code == 0 && signal == 0;
  }
};

struct inherited_descriptor {
  int source;
  int destination;
};

class child_process {
public:
  child_process(const child_process &) = delete;
  child_process &operator=(const child_process &) = delete;
  child_process(child_process &&other) noexcept;
  child_process &operator=(child_process &&) = delete;
  ~child_process();

  [[nodiscard]] static std::expected<child_process, std::string>
  launch(std::span<const std::string> arguments,
         const std::filesystem::path &output,
         const std::filesystem::path &diagnostics,
         std::optional<inherited_descriptor> descriptor = {});

  [[nodiscard]] pid_t pid() const noexcept { return pid_; }
  [[nodiscard]] std::expected<std::optional<child_status>, std::string> poll();
  [[nodiscard]] std::expected<child_status, std::string>
  wait_until(std::chrono::steady_clock::time_point deadline,
             bool (*interrupted)() noexcept);
  [[nodiscard]] std::expected<void, std::string> signal_group(int signal) const;

private:
  explicit child_process(pid_t pid) noexcept : pid_(pid) {}

  pid_t pid_;
  std::optional<child_status> status_;
};

} // namespace flow::bench::profiling
