#include "command-line.hpp"

namespace flow::format {

auto split_command(std::string_view command)
    -> std::expected<std::vector<std::string>, std::string> {
  if (command.size() > std::size_t{4} * 1024 * 1024)
    return std::unexpected{"compilation command exceeds size limit"};

  enum class quote : unsigned char { none, single, double_quote };

  quote current = quote::none;

  bool active = false;

  std::string word;

  std::vector<std::string> result;
  auto append = [&] {
    result.push_back(word);
    word.clear();

    active = false;
  };

  for (std::size_t index = 0; index < command.size(); ++index) {
    char const character = command[index];
    if (character == '\0')
      return std::unexpected{"NUL in compilation command"};
    if (current == quote::single) {
      if (character == '\'')
        current = quote::none;
      else
        word.push_back(character);

      continue;
    }

    if (character == '\\') {
      if (++index == command.size())
        return std::unexpected{"unfinished compilation command escape"};

      char const escaped = command[index];
      if (escaped == '\0')
        return std::unexpected{"NUL in compilation command"};
      if (current == quote::double_quote && escaped != '\\' && escaped != '"')
        word.push_back('\\');

      word.push_back(escaped);

      active = true;

      continue;
    }
    if (character == '"') {
      current =
          current == quote::double_quote ? quote::none : quote::double_quote;
      active = true;

      continue;
    }
    if (character == '\'' && current == quote::none) {
      current = quote::single;
      active = true;

      continue;
    }
    if (current == quote::none && (character == ' ' || character == '\t' ||
                                   character == '\r' || character == '\n')) {
      if (active)
        append();

      continue;
    }

    word.push_back(character);

    active = true;
  }

  if (current != quote::none)
    return std::unexpected{"unfinished compilation command quote"};

  if (active)
    append();

  return result;
}

} // namespace flow::format
