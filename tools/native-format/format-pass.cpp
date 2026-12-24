#include "format-pass.hpp"

#include <algorithm>
#include <atomic>
#include <exception>
#include <filesystem>
#include <thread>

namespace flow::format {
namespace {

auto format_once(std::span<std::string const> sandbox,
                 std::map<std::string, source_context> const &contexts,
                 std::map<std::string, std::string> const &inputs,
                 formatter_runner const &run, std::size_t jobs,
                 std::function<void(std::string_view)> const &diagnostics,
                 bool allow_wsl_only)
    -> std::expected<std::map<std::string, std::string>, std::string> {
  struct task {
    std::string path;
    std::string input;
    std::vector<std::string> command;
  };

  std::vector<task> tasks;

  for (auto const &[path, input] : inputs) {
    std::filesystem::path const name{path};
    if (path.empty() || name == "." || path.find('\0') != std::string::npos ||
        name.is_absolute() || name.lexically_normal() != name ||
        *name.begin() == "..")
      return std::unexpected{"invalid formatting path: " + path};

    auto const context = contexts.find(path);
    if (context == contexts.end())
      return std::unexpected{"missing formatting context: " + path};

    std::vector<std::string> command{sandbox.begin(), sandbox.end()};
    for (auto const *arg :
         {"--mode=full", "--verify-parse", "--style=file:/src/.clang-format",
          "--wsl-config=/src/.clang-wsl"})
      command.emplace_back(arg);

    command.emplace_back("--assume-filename=/src/" + path);

    command.insert(command.end(), context->second.options.begin(),
                   context->second.options.end());
    if (allow_wsl_only)
      command.emplace_back("--fallback-wsl-only");

    if (context->second.flags) {
      command.emplace_back("--");
      command.insert(command.end(), context->second.flags->begin(),
                     context->second.flags->end());
    } else {
      command.emplace_back("-p");
      command.emplace_back("/database");
    }

    tasks.push_back({path, input, std::move(command)});
  }

  using result_type = std::expected<process_output, std::string>;

  std::vector<result_type> results(tasks.size());
  std::vector<std::exception_ptr> exceptions(tasks.size());

  std::atomic<std::size_t> next{0};
  {
    std::vector<std::jthread> workers;

    auto const count = std::min(jobs, tasks.size());

    workers.reserve(count);
    for (std::size_t i = 0; i < count; ++i)
      workers.emplace_back([&] {
        for (;;) {
          auto const index = next.fetch_add(1, std::memory_order_relaxed);
          if (index >= tasks.size())
            break;
          try {
            results[index] = run(tasks[index].command, tasks[index].input);
          } catch (...) {
            exceptions[index] = std::current_exception();
          }
        }
      });
  }

  std::map<std::string, std::string> output;

  for (std::size_t i = 0; i < tasks.size(); ++i) {
    if (exceptions[i])
      std::rethrow_exception(exceptions[i]);

    auto &result = results[i];
    auto const &path = tasks[i].path;

    if (!result)
      return std::unexpected{"formatter failed for " + path + ": " +
                             result.error()};

    if (diagnostics && !result->diagnostics.empty())
      diagnostics(result->diagnostics);

    if (!allow_wsl_only &&
        result->diagnostics.find(": using WSL-only: ") != std::string::npos)
      return std::unexpected{"unexpected fallback in strict mode: " + path};

    output.emplace(path, std::move(result->output));
  }

  return output;
}
} // namespace

auto format_twice(std::span<std::string const> sandbox,
                  std::map<std::string, source_context> const &contexts,
                  std::map<std::string, std::string> const &originals,
                  formatter_runner const &run, snapshot_update const &update,
                  std::size_t jobs,
                  std::function<void(std::string_view)> const &diagnostics,
                  bool allow_wsl_only)
    -> std::expected<std::map<std::string, std::string>, std::string> {
  if (jobs == 0)
    return std::unexpected{"formatter jobs must be positive"};

  auto first = format_once(sandbox, contexts, originals, run, jobs, diagnostics,
                           allow_wsl_only);
  if (!first)
    return first;

  auto installed = update(*first);
  if (!installed)
    return std::unexpected{"cannot update formatter snapshot: " +
                           installed.error()};

  auto second = format_once(sandbox, contexts, *first, run, jobs, diagnostics,
                            allow_wsl_only);
  if (!second)
    return second;
  if (*first != *second)
    return std::unexpected{"non-idempotent formatter output"};

  return first;
}

} // namespace flow::format
