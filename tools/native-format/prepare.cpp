#include "prepare.hpp"

#include <array>
#include <system_error>

namespace flow::format {

auto prepare(std::filesystem::path const &root, int jobs,
             std::filesystem::path const &clang_dir, command_runner const &run)
    -> std::expected<void, std::string> {
  if (jobs < 1 || !run)
    return std::unexpected{"invalid prepare options"};

  std::error_code error;

  auto const source = std::filesystem::canonical(root, error);
  if (error ||
      !std::filesystem::is_regular_file(source / "CMakeLists.txt", error) ||
      error)
    return std::unexpected{"invalid project root"};

  auto const clang = std::filesystem::canonical(clang_dir, error);
  if (error ||
      !std::filesystem::is_regular_file(clang / "ClangConfig.cmake", error) ||
      error)
    return std::unexpected{"ClangConfig.cmake missing from " +
                           clang_dir.string()};

  std::array configure{
      std::string{"cmake"},  std::string{"--preset"},
      std::string{"format"}, std::string{"-S"},
      source.string(),       std::string{"-DClang_DIR="} + clang.string()};

  auto const configured = run(configure);
  if (!configured)
    return std::unexpected{"configure format preset: " + configured.error()};

  std::array build{std::string{"cmake"},
                   std::string{"--build"},
                   (source / "build/format").string(),
                   std::string{"--target"},
                   std::string{"flow-format-recipes"},
                   std::string{"--parallel"},
                   std::to_string(jobs)};

  auto const built = run(build);
  if (!built)
    return std::unexpected{"build format recipes: " + built.error()};

  return {};
}

} // namespace flow::format
