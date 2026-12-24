#include "sandbox.hpp"

namespace flow::format {

auto sandbox_command(std::filesystem::path const &runtime,
                     std::filesystem::path const &sources,
                     std::filesystem::path const &database,
                     std::filesystem::path const &directory)
    -> std::expected<std::vector<std::string>, std::string> {
  if (!runtime.is_absolute() || !sources.is_absolute() ||
      !database.is_absolute() ||
      runtime.native().find('\0') != std::string::npos ||
      sources.native().find('\0') != std::string::npos ||
      database.native().find('\0') != std::string::npos ||
      !directory.is_absolute() || directory.lexically_normal() != directory ||
      directory.native().find('\0') != std::string::npos) {
    return std::unexpected{"invalid sandbox path"};
  }

  auto const relative = directory.lexically_relative("/src");
  if (relative.empty() || relative.is_absolute() || *relative.begin() == "..")
    return std::unexpected{"sandbox directory must be inside /src"};

  return std::vector<std::string>{"/usr/bin/bwrap",
                                  "--ro-bind",
                                  database.string(),
                                  "/database",
                                  "--die-with-parent",
                                  "--clearenv",
                                  "--setenv",
                                  "LC_ALL",
                                  "C",
                                  "--setenv",
                                  "SOURCE_DATE_EPOCH",
                                  "0",
                                  "--ro-bind",
                                  (runtime / "usr").string(),
                                  "/usr",
                                  "--ro-bind",
                                  (runtime / "formatter").string(),
                                  "/formatter",
                                  "--ro-bind",
                                  sources.string(),
                                  "/src",
                                  "--symlink",
                                  "usr/lib",
                                  "/lib",
                                  "--symlink",
                                  "usr/lib",
                                  "/lib64",
                                  "--chdir",
                                  directory.string(),
                                  "--",
                                  "/usr/lib/ld-linux-x86-64.so.2",
                                  "--inhibit-cache",
                                  "--library-path",
                                  "/usr/lib",
                                  "/formatter"};
}

auto verify_formatter_version(std::span<std::string const> base,
                              runtime_manifest const &manifest,
                              sandbox_runner const &run)
    -> std::expected<void, std::string> {
  std::vector<std::string> command{base.begin(), base.end()};
  command.emplace_back("--version");

  auto result = run(command);
  if (!result)
    return std::unexpected{"formatter version probe: " + result.error()};

  auto const expected = "clang-wsl-format " + manifest.clang_wsl_version +
                        " (LLVM " + manifest.llvm_version + ",";
  if (!result->starts_with(expected))
    return std::unexpected{"unexpected formatter version from pinned runtime"};

  return {};
}

} // namespace flow::format
