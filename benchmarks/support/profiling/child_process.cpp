#include "child_process.hpp"

#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <system_error>
#include <thread>
#include <unistd.h>
#include <utility>
#include <vector>

extern char **environ;

namespace flow::bench::profiling {
namespace {

using namespace std::chrono_literals;

volatile std::sig_atomic_t caught_interrupt = 0;

extern "C" void catch_interrupt(int) noexcept { caught_interrupt = 1; }

std::string process_error(const std::string &action, int code) {
  return action + ": " +
         std::error_code(code, std::generic_category()).message();
}

struct spawn_configuration {
  posix_spawn_file_actions_t *actions;
  posix_spawnattr_t *attributes;

  int configure(const std::filesystem::path &output,
                const std::filesystem::path &diagnostics,
                std::optional<inherited_descriptor> descriptor) const {
    if (const auto error = posix_spawn_file_actions_addopen(
            actions, STDOUT_FILENO, output.c_str(),
            O_WRONLY | O_CREAT | O_TRUNC, 0600)) {
      return error;
    }

    if (const auto error = posix_spawn_file_actions_addopen(
            actions, STDERR_FILENO, diagnostics.c_str(),
            O_WRONLY | O_CREAT | O_TRUNC, 0600)) {
      return error;
    }

    if (descriptor) {
      if (const auto error = posix_spawn_file_actions_adddup2(
              actions, descriptor->source, descriptor->destination)) {
        return error;
      }
    }

    sigset_t defaults;
    sigemptyset(&defaults);
    sigaddset(&defaults, SIGINT);
    sigaddset(&defaults, SIGTERM);
    if (const auto error =
            posix_spawnattr_setsigdefault(attributes, &defaults)) {
      return error;
    }
    if (const auto error = posix_spawnattr_setpgroup(attributes, 0)) {
      return error;
    }

    return posix_spawnattr_setflags(attributes, POSIX_SPAWN_SETPGROUP |
                                                    POSIX_SPAWN_SETSIGDEF);
  }
};

} // namespace

bool interrupt_scope::install() noexcept {
  struct sigaction action{};
  action.sa_handler = catch_interrupt;
  sigemptyset(&action.sa_mask);

  caught_interrupt = 0;
  installed_ = sigaction(SIGINT, &action, &previous_) == 0;

  return installed_;
}

bool interrupt_scope::interrupted() noexcept { return caught_interrupt != 0; }

interrupt_scope::~interrupt_scope() {
  if (installed_) {
    sigaction(SIGINT, &previous_, nullptr);
  }
}

child_process::child_process(child_process &&other) noexcept
    : pid_(std::exchange(other.pid_, 0)), status_(other.status_) {}

child_process::~child_process() {
  if (pid_ == 0) {
    return;
  }
  // The group may contain descendants after its leader exits.
  kill(-pid_, SIGKILL);

  while (waitpid(pid_, nullptr, 0) == -1 && errno == EINTR) {
  }
}

std::expected<child_process, std::string>
child_process::launch(std::span<const std::string> arguments,
                      const std::filesystem::path &output,
                      const std::filesystem::path &diagnostics,
                      std::optional<inherited_descriptor> descriptor) {
  if (arguments.empty() || arguments.front().empty()) {
    return std::unexpected("empty executable");
  }
  // Build an owned, writable argv as required by the POSIX interface.
  std::vector<std::string> strings{arguments.begin(), arguments.end()};

  std::vector<char *> argv;

  argv.reserve(strings.size() + 1);
  for (auto &argument : strings) {
    if (argument.find('\0') != std::string::npos) {
      return std::unexpected("process argument contains NUL");
    }

    argv.push_back(argument.data());
  }

  argv.push_back(nullptr);

  posix_spawn_file_actions_t actions;
  if (const auto error = posix_spawn_file_actions_init(&actions)) {
    return std::unexpected(
        process_error("initialize process descriptors", error));
  }

  struct file_actions_cleanup {
    posix_spawn_file_actions_t &value;
    ~file_actions_cleanup() { posix_spawn_file_actions_destroy(&value); }
  } action_cleanup{actions};

  posix_spawnattr_t attributes;
  if (const auto error = posix_spawnattr_init(&attributes)) {
    return std::unexpected(
        process_error("initialize process attributes", error));
  }

  struct attributes_cleanup {
    posix_spawnattr_t &value;
    ~attributes_cleanup() { posix_spawnattr_destroy(&value); }
  } attr_cleanup{attributes};
  if (const auto error = spawn_configuration{&actions, &attributes}.configure(
          output, diagnostics, descriptor)) {
    return std::unexpected(process_error("configure child process", error));
  }

  pid_t pid = 0;
  if (const auto error = posix_spawnp(&pid, argv.front(), &actions, &attributes,
                                      argv.data(), environ)) {
    return std::unexpected(process_error("launch " + arguments.front(), error));
  }

  return child_process{pid};
}

std::expected<std::optional<child_status>, std::string> child_process::poll() {
  if (status_) {
    return status_;
  }
  // Keep the leader unreaped so its process-group ID cannot be reused.
  siginfo_t status{};

  int result;
  do {
    result = waitid(P_PID, static_cast<id_t>(pid_), &status,
                    WEXITED | WNOHANG | WNOWAIT);
  } while (result == -1 && errno == EINTR);
  if (result == -1) {
    return std::unexpected(process_error("wait for child process", errno));
  }

  if (status.si_pid != 0) {
    status_ = status.si_code == CLD_EXITED ? child_status{status.si_status, 0}
                                           : child_status{-1, status.si_status};
  }

  return status_;
}

std::expected<child_status, std::string>
child_process::wait_until(std::chrono::steady_clock::time_point deadline,
                          bool (*interrupted)() noexcept) {
  for (;;) {
    if (interrupted()) {
      return std::unexpected("interrupted by SIGINT");
    }

    const auto result = poll();
    if (!result) {
      return std::unexpected(result.error());
    }
    if (*result) {
      return **result;
    }

    if (std::chrono::steady_clock::now() >= deadline) {
      return std::unexpected("child process timed out");
    }

    std::this_thread::sleep_for(10ms);
  }
}

std::expected<void, std::string> child_process::signal_group(int signal) const {
  if (kill(-pid_, signal) == -1 && errno != ESRCH) {
    return std::unexpected(process_error("signal child process group", errno));
  }

  return {};
}

} // namespace flow::bench::profiling
