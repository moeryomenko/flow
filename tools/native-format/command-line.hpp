#pragma once

#include <expected>
#include <string>
#include <string_view>
#include <vector>

namespace flow::format {

// Parses a compilation database command without invoking a shell or
// expanding variables. Unterminated quotes and escapes are errors.
[[nodiscard]] auto split_command(std::string_view command)
    -> std::expected<std::vector<std::string>, std::string>;

} // namespace flow::format
