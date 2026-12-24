#pragma once

#include "snapshot.hpp"

#include <expected>
#include <filesystem>
#include <functional>
#include <map>
#include <string>

namespace flow::format {

struct publish_hooks {
  std::function<bool()> interrupted;
  // Called before each replacement; rollback is true for restoration moves.
  std::function<std::expected<void, std::string>(std::filesystem::path const &,
                                                 bool rollback)>
      before_move;
};

// Requires the shared worktree lock. A surviving journal means recovery is
// required; in that case backup files are deliberately retained.
[[nodiscard]] auto
publish_sources(source_snapshot const &snapshot,
                std::map<std::string, std::string> const &results,
                std::filesystem::path const &journal,
                publish_hooks const &hooks = {})
    -> std::expected<void, std::string>;

} // namespace flow::format
