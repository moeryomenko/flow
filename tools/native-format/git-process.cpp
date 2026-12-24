#include "git-process.hpp"

#include "child_process.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include <vector>

namespace flow::format {
namespace {

class descriptor {
public:
  explicit descriptor(int value = -1) noexcept : value_(value) {}
  descriptor(descriptor const &) = delete;
  descriptor &operator=(descriptor const &) = delete;
  ~descriptor() {
    if (value_ >= 0)
      close(value_);
  }
  [[nodiscard]] auto get() const noexcept -> int { return value_; }

private:
  int value_;
};

class temporary_directory {
public:
  explicit temporary_directory(std::filesystem::path path)
      : path_(std::move(path)) {}
  temporary_directory(temporary_directory const &) = delete;
  temporary_directory &operator=(temporary_directory const &) = delete;
  ~temporary_directory() {
    std::error_code ignored;
    std::filesystem::remove_all(path_, ignored);
  }
  [[nodiscard]] auto path() const -> std::filesystem::path const & {
    return path_;
  }
  [[nodiscard]] auto cleanup() const -> std::expected<void, std::string> {
    std::error_code error;

    std::filesystem::remove_all(path_, error);
    if (error)
      return std::unexpected{"remove process directory: " + error.message()};

    return {};
  }

private:
  std::filesystem::path path_;
};

auto io_error(std::string_view action) -> std::string {
  return std::string{action} + ": " + std::strerror(errno);
}

auto private_fd(int fd) noexcept -> int {
  if (fd < 0 || fd > STDERR_FILENO)
    return fd;
  auto const duplicate = fcntl(fd, F_DUPFD_CLOEXEC, STDERR_FILENO + 1);
  auto const saved_error = errno;
  close(fd);
  errno = saved_error;

  return duplicate;
}

auto drain(int fd, std::string &output, std::size_t limit, bool &eof)
    -> std::expected<void, std::string> {
  std::array<char, 8192> buffer{};

  for (;;) {
    auto const count = read(fd, buffer.data(), buffer.size());
    if (count > 0) {
      auto const size = static_cast<std::size_t>(count);
      if (size > limit - output.size())
        return std::unexpected{"process output limit exceeded"};

      output.append(buffer.data(), size);

      return {};
    } else if (count == 0) {
      eof = true;

      return {};
    } else if (errno == EINTR) {
      continue;
    } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
      return {};
    } else {
      return std::unexpected{io_error("read process output")};
    }
  }
}

} // namespace

static auto
run_bounded(std::span<std::string const> command,
            std::filesystem::path const &scratch, std::string_view input,
            std::chrono::milliseconds timeout, std::size_t output_limit,
            bool (*interrupted)() noexcept, std::string_view label)
    -> std::expected<process_output, std::string> {
  if (command.empty() || command.front().empty() || timeout.count() <= 0 ||
      !interrupted || input.size() > output_limit)
    return std::unexpected{"invalid " + std::string{label} +
                           " process options"};

  auto pattern = (scratch / "flow-git-XXXXXX").string();

  std::vector<char> name(pattern.begin(), pattern.end());

  name.push_back('\0');
  if (!mkdtemp(name.data()))
    return std::unexpected{io_error("create process directory")};

  temporary_directory const directory{std::filesystem::path{name.data()}};
  auto invocation = [&]() -> std::expected<process_output, std::string> {
    auto const request = directory.path() / "input";
    auto const output = directory.path() / "stdout";
    auto const errors = directory.path() / "stderr";
    descriptor const input_fd{private_fd(
        open(request.c_str(), O_CREAT | O_EXCL | O_RDWR | O_CLOEXEC, 0600))};
    if (input_fd.get() < 0)
      return std::unexpected{io_error("create process input")};
    while (!input.empty()) {
      auto const amount = std::min(input.size(), std::size_t{8192});
      auto const written = write(input_fd.get(), input.data(), amount);
      if (written < 0 && errno == EINTR)
        continue;
      if (written <= 0)
        return std::unexpected{io_error("write process input")};

      input.remove_prefix(static_cast<std::size_t>(written));
    }

    if (lseek(input_fd.get(), 0, SEEK_SET) < 0)
      return std::unexpected{io_error("rewind process input")};
    if (mkfifo(output.c_str(), 0600) != 0 || mkfifo(errors.c_str(), 0600) != 0)
      return std::unexpected{io_error("create process output pipes")};
    descriptor const out_fd{
        private_fd(open(output.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC))};
    if (out_fd.get() < 0)
      return std::unexpected{io_error("open process output pipe")};
    descriptor const err_fd{
        private_fd(open(errors.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC))};
    if (err_fd.get() < 0)
      return std::unexpected{io_error("open process error pipe")};

    auto child = bench::profiling::child_process::launch(
        command, output, errors,
        bench::profiling::inherited_descriptor{input_fd.get(), STDIN_FILENO});
    if (!child)
      return std::unexpected{child.error()};

    auto const deadline = std::chrono::steady_clock::now() + timeout;

    std::string result;

    std::string diagnostics;

    bool out_eof = false;

    bool err_eof = false;

    for (;;) {
      if (interrupted())
        return std::unexpected{std::string{label} + " process interrupted"};

      if (std::chrono::steady_clock::now() >= deadline)
        return std::unexpected{std::string{label} + " process timed out"};

      auto out = drain(out_fd.get(), result, output_limit, out_eof);
      if (!out)
        return std::unexpected{out.error()};

      auto err = drain(err_fd.get(), diagnostics, output_limit, err_eof);
      if (!err)
        return std::unexpected{err.error()};

      auto status = child->poll();
      if (!status)
        return std::unexpected{status.error()};
      if (*status && out_eof && err_eof) {
        if (!(**status).success())
          return std::unexpected{
              std::string{label} +
              " process failed: exit=" + std::to_string((**status).exit_code) +
              " signal=" + std::to_string((**status).signal) + "; " +
              diagnostics};

        return process_output{std::move(result), std::move(diagnostics)};
      }

      std::array<pollfd, 2> fds{{{out_eof ? -1 : out_fd.get(), POLLIN, 0},
                                 {err_eof ? -1 : err_fd.get(), POLLIN, 0}}};
      auto const polled = poll(fds.data(), fds.size(), 10);
      if (polled < 0 && errno != EINTR)
        return std::unexpected{io_error("poll process output")};
    }
  }();
  auto const cleanup = directory.cleanup();
  if (!cleanup)
    return std::unexpected{cleanup.error()};

  return invocation;
}

auto run_command(std::span<std::string const> command,
                 std::filesystem::path const &scratch, std::string_view input,
                 std::chrono::milliseconds timeout, std::size_t output_limit,
                 bool (*interrupted)() noexcept)
    -> std::expected<process_output, std::string> {
  return run_bounded(command, scratch, input, timeout, output_limit,
                     interrupted, "command");
}

auto run_git(std::filesystem::path const &repository,
             std::span<std::string const> arguments,
             std::filesystem::path const &scratch, std::string_view input,
             std::chrono::milliseconds timeout, std::size_t output_limit,
             bool (*interrupted)() noexcept)
    -> std::expected<std::string, std::string> {
  if (arguments.empty())
    return std::unexpected{"invalid Git process options"};

  std::vector<std::string> command{"git", "-C", repository.string()};
  command.insert(command.end(), arguments.begin(), arguments.end());

  auto result = run_bounded(command, scratch, input, timeout, output_limit,
                            interrupted, "Git");
  if (!result)
    return std::unexpected{result.error()};

  return std::move(result->output);
}

} // namespace flow::format
