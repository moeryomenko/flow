#pragma once

#include "format-pass.hpp"

#include <expected>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>

namespace flow::format {

[[nodiscard]] auto select_context(
    std::filesystem::path const &path, std::set<std::string> const &known,
    std::optional<std::string> const &recipe,
    std::map<std::filesystem::path, std::filesystem::path> const &header_tus)
    -> std::expected<source_context, std::string>;

} // namespace flow::format
