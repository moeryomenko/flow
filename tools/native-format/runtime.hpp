#pragma once

#include <expected>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace flow::format {

struct runtime_manifest {
  std::string formatter_digest;
  std::string clang_wsl_version;
  std::string llvm_version;
  std::vector<std::filesystem::path> external_roots;
  std::vector<std::filesystem::path> compilers;
  std::map<std::string, std::string> system_files;
  std::map<std::string, std::string> header_packages;
};

// Parses the checked-in manifest; invalid types and unsafe paths are errors.
[[nodiscard]] auto read_runtime_manifest(std::filesystem::path const &path)
    -> std::expected<runtime_manifest, std::string>;

// Creates a new runtime directory and verifies every copied file and package
// inventory. The caller supplies a trusted parent and owns final cleanup.
// mtree_root is normally /var/lib/pacman/local and is injectable for tests.
[[nodiscard]] auto project_runtime(runtime_manifest const &manifest,
                                   std::filesystem::path const &formatter,
                                   std::filesystem::path const &runtime,
                                   std::filesystem::path const &mtree_root)
    -> std::expected<void, std::string>;

} // namespace flow::format
