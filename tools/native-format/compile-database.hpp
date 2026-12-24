#pragma once

#include "compile-context.hpp"

#include <expected>
#include <filesystem>
#include <string>
#include <vector>

namespace flow::format {

// Every input database is captured and every entry is validated, even when
// another entry names the same source. Results are ordered by virtual source.
[[nodiscard]] auto
load_compile_databases(std::vector<std::filesystem::path> const &directories,
                       source_snapshot &snapshot,
                       runtime_manifest const &manifest)
    -> std::expected<std::vector<normalized_entry>, std::string>;

} // namespace flow::format
