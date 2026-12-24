#pragma once

#include <expected>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace flow::format {

// The caller supplies existing, canonical, private directories, with an empty
// destination, and coordinates other writers. The snapshot rejects symlinks
// and checks captured inputs again before their results are used. It cannot
// detect an ABA modification. Discard the snapshot after any failed operation.
class source_snapshot {
public:
  source_snapshot(std::filesystem::path root,
                  std::filesystem::path destination);

  [[nodiscard]] auto copy(std::filesystem::path const &relative)
      -> std::expected<void, std::string>;
  [[nodiscard]] auto capture_index(std::filesystem::path const &relative,
                                   std::string_view bytes, bool executable)
      -> std::expected<void, std::string>;
  [[nodiscard]] auto is_index(std::filesystem::path const &relative) const
      -> bool;
  [[nodiscard]] auto directory(std::filesystem::path const &relative)
      -> std::expected<void, std::string>;
  [[nodiscard]] auto tree(std::filesystem::path const &relative)
      -> std::expected<void, std::string>;
  [[nodiscard]] auto
  replace(std::map<std::filesystem::path, std::string> const &files)
      -> std::expected<void, std::string>;
  [[nodiscard]] auto
  verify(std::set<std::filesystem::path> const &allowed = {}) const
      -> std::expected<void, std::string>;
  // Returns the original captured bytes, even after replace(). The view
  // remains valid while this snapshot is alive and is not moved.
  [[nodiscard]] auto content(std::filesystem::path const &relative) const
      -> std::expected<std::string_view, std::string>;
  [[nodiscard]] auto permissions(std::filesystem::path const &relative) const
      -> std::expected<std::filesystem::perms, std::string>;
  [[nodiscard]] auto root() const noexcept -> std::filesystem::path const & {
    return root_;
  }

private:
  struct file_state {
    std::filesystem::perms permissions;
    std::string bytes;
    bool index = false;
  };
  std::filesystem::path root_;
  std::filesystem::path destination_;
  std::map<std::filesystem::path, file_state> files_;
  std::map<std::filesystem::path, std::vector<std::string>> directories_;
  std::size_t total_bytes_ = 0;
};

} // namespace flow::format
