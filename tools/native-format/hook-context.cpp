#include "hook-context.hpp"

#include <nlohmann/json.hpp>

namespace flow::format {

auto parse_hook_context(std::string_view input)
    -> std::expected<std::vector<std::string>, std::string> {
  if (input.size() > std::size_t{4} * 1024 * 1024)
    return std::unexpected{"hook context exceeds size limit"};

  auto data = nlohmann::json::parse(input.begin(), input.end(), nullptr, false);
  if (data.is_discarded() || !data.is_array())
    return std::unexpected{"hook context must be a JSON array"};

  std::vector<std::string> result;

  for (auto const &value : data) {
    if (!value.is_string())
      return std::unexpected{"hook context must contain strings"};

    auto text = value.get<std::string>();
    if (text.empty() || text.find('\0') != std::string::npos)
      return std::unexpected{"hook context contains an invalid string"};

    result.push_back(std::move(text));
  }

  return result;
}

} // namespace flow::format
