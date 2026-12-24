#pragma once

#include <expected>
#include <string>
#include <string_view>
#include <vector>

namespace flow::format {

// Parses a bounded JSON array of nonempty context strings.
[[nodiscard]] auto parse_hook_context(std::string_view input)
    -> std::expected<std::vector<std::string>, std::string>;

} // namespace flow::format
