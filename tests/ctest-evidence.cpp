#include "native-evidence/verify.hpp"

#include <cerrno>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <process.h>
#include <sys/stat.h>
#else
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;
using json = nlohmann::ordered_json;

void write(const fs::path &path, const std::string &value) {
  std::ofstream out(path, std::ios::binary);
  if (!(out << value))
    throw std::runtime_error("cannot write " + path.string());
}

void write_json(const fs::path &path, const json &value) {
  write(path, value.dump(2, ' ', true) + "\n");
}

int run(const fs::path &output, const std::string &phase,
        const std::vector<std::string> &command) {
  write_json(output / (phase + ".argv.json"), command);
#ifndef _WIN32
  const auto pid = fork();
  if (pid == -1)
    throw std::runtime_error("fork failed");
  if (pid == 0) {
    const auto stdout_fd = open((output / (phase + ".log")).c_str(),
                                O_WRONLY | O_CREAT | O_TRUNC, 0666);
    const auto stderr_fd = open((output / (phase + ".stderr")).c_str(),
                                O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (stdout_fd < 0 || stderr_fd < 0 || dup2(stdout_fd, STDOUT_FILENO) < 0 ||
        dup2(stderr_fd, STDERR_FILENO) < 0)
      _exit(127);
    close(stdout_fd);

    close(stderr_fd);

    setenv("SCHED_FLOW_TEST_EVIDENCE_DIR", (output / "children").c_str(), 1);

    std::vector<char *> args;
    for (const auto &arg : command)
      args.push_back(const_cast<char *>(arg.c_str()));

    args.push_back(nullptr);
    execvp(args.front(), args.data());

    _exit(127);
  }
  int status = 0;

  while (waitpid(pid, &status, 0) == -1) {
    if (errno != EINTR)
      throw std::runtime_error("waitpid failed");
  }

  const auto code = WIFEXITED(status) ? WEXITSTATUS(status) : -WTERMSIG(status);
#else
  const auto stdout_fd =
      _wopen((output / (phase + ".log")).c_str(),
             _O_WRONLY | _O_CREAT | _O_TRUNC | _O_BINARY, _S_IREAD | _S_IWRITE);
  const auto stderr_fd =
      _wopen((output / (phase + ".stderr")).c_str(),
             _O_WRONLY | _O_CREAT | _O_TRUNC | _O_BINARY, _S_IREAD | _S_IWRITE);
  if (stdout_fd < 0 || stderr_fd < 0)
    throw std::runtime_error("cannot open process output");
  const auto old_stdout = _dup(1), old_stderr = _dup(2);

  if (old_stdout < 0 || old_stderr < 0 || _dup2(stdout_fd, 1) ||
      _dup2(stderr_fd, 2))
    throw std::runtime_error("cannot redirect process output");
  _close(stdout_fd);
  _close(stderr_fd);
  const auto *previous = _wgetenv(L"SCHED_FLOW_TEST_EVIDENCE_DIR");
  const std::wstring old_environment = previous ? previous : L"";
  _wputenv_s(L"SCHED_FLOW_TEST_EVIDENCE_DIR", (output / "children").c_str());
  // The Microsoft CRT parses a command line, so quote each argument using
  // its backslash-before-quote rules before passing it to _wspawnvp.
  const auto quote = [](const std::wstring &value) {
    std::wstring result = L"\"";
    std::size_t slashes = 0;

    for (const auto ch : value) {
      if (ch == L'\\') {
        ++slashes;
        continue;
      }

      if (ch == L'\"')
        result.append(slashes * 2 + 1, L'\\');
      else
        result.append(slashes, L'\\');
      slashes = 0;
      result.push_back(ch);
    }
    result.append(slashes * 2, L'\\');
    result.push_back(L'\"');

    return result;
  };
  std::vector<std::wstring> wide;

  for (const auto &arg : command)
    wide.push_back(quote(fs::path(arg).wstring()));
  std::vector<const wchar_t *> args;

  for (const auto &arg : wide)
    args.push_back(arg.c_str());
  args.push_back(nullptr);
  const auto executable = fs::path(command.front()).wstring();
  const auto result = _wspawnvp(_P_WAIT, executable.c_str(), args.data());
  _wputenv_s(L"SCHED_FLOW_TEST_EVIDENCE_DIR", old_environment.c_str());
  _dup2(old_stdout, 1);
  _dup2(old_stderr, 2);
  _close(old_stdout);
  _close(old_stderr);
  const auto code = result == -1 ? 127 : static_cast<int>(result);
#endif
  write(output / (phase + ".exit"), std::to_string(code) + "\n");

  return code;
}

int main(int argc, char **argv) {
  try {
    std::string ctest = "ctest", build, output, config, filter;

    std::set<std::string> required;

    std::map<std::string, std::string> allowed;

    std::vector<std::string> children;

    for (int i = 1; i < argc; ++i) {
      const std::string option = argv[i];

      const auto next = [&]() -> std::string {
        if (++i >= argc)
          throw std::runtime_error("missing argument for " + option);

        return argv[i];
      };
      if (option == "--ctest")
        ctest = next();
      else if (option == "--build-dir")
        build = next();
      else if (option == "--output")
        output = next();
      else if (option == "--config")
        config = next();
      else if (option == "--filter")
        filter = next();
      else if (option == "--require") {
        const auto value = next();
        if (!required.insert(value).second)
          throw std::runtime_error("duplicate required test: " + value);
      } else if (option == "--require-file") {
        const auto path = next();

        std::ifstream input(path);
        if (!input)
          throw std::runtime_error("cannot read " + path);
        for (std::string value; std::getline(input, value);) {
          if (!value.empty() && value.back() == '\r')
            value.pop_back();
          if (!value.empty() && !required.insert(value).second)
            throw std::runtime_error("duplicate required test: " + value);
        }
      } else if (option == "--allow-skip") {
        const auto name = next(), reason = next();
        if (reason.empty() || !allowed.emplace(name, reason).second)
          throw std::runtime_error("invalid allowed skip: " + name);
      } else if (option == "--child")
        children.push_back(next());
      else
        throw std::runtime_error("unknown option: " + option);
    }

    if (build.empty() || output.empty())
      throw std::runtime_error("--build-dir and --output are required");

    const auto dir = fs::absolute(output).lexically_normal();
    if (!fs::create_directories(dir))
      throw std::runtime_error("output directory already exists: " +
                               dir.string());

    std::vector<std::string> command{
        ctest, "--test-dir", fs::absolute(build).lexically_normal().string()};
    if (!config.empty()) {
      command.push_back("-C");
      command.push_back(config);
    }

    if (!filter.empty()) {
      command.push_back("-R");
      command.push_back(filter);
    }

    write_json(dir / "expected.json", {{"required", required},
                                       {"allowed_skips", allowed},
                                       {"children", children}});

    auto registered = command;
    registered.push_back("--show-only=json-v1");
    run(dir, "registered", registered);
    command.insert(command.end(),
                   {"--no-tests=error", "--output-on-failure", "--output-junit",
                    (dir / "results.xml").string()});
    run(dir, "ctest", command);

    const auto verdict = flow::test_evidence::verify(dir);

    write_json(dir / "verdict.json", verdict);
    for (const auto &problem : verdict.at("problems"))
      std::cerr << problem.get<std::string>() << '\n';

    return verdict.at("problems").empty() ? 0 : 1;
  } catch (const std::exception &e) {
    std::cerr << e.what() << '\n';

    return 2;
  }
}
