#include "counters.hpp"

#include <algorithm>
#include <array>
#include <iterator>
#include <cctype>
#include <fstream>
#include <ios>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace flow::bench::profiling {
namespace {

using json = nlohmann::json;

struct codepoint {
  char32_t value;
  std::size_t offset;
};

std::optional<std::vector<codepoint>> decode(std::string_view text) {
  std::vector<codepoint> result;

  for (std::size_t i = 0; i < text.size();) {
    const auto first =
        static_cast<unsigned int>(static_cast<unsigned char>(text[i]));
    char32_t value = first;

    std::size_t length = 1;

    if (first >= 0xc2 && first <= 0xdf) {
      value = first & 0x1fU;
      length = 2;
    } else if (first >= 0xe0 && first <= 0xef) {
      value = first & 0x0fU;
      length = 3;
    } else if (first >= 0xf0 && first <= 0xf4) {
      value = first & 0x07U;
      length = 4;
    } else if (first >= 0x80) {
      return std::nullopt;
    }

    if (i + length > text.size())
      return std::nullopt;
    for (std::size_t j = 1; j < length; ++j) {
      const auto next =
          static_cast<unsigned int>(static_cast<unsigned char>(text[i + j]));
      if ((next & 0xc0U) != 0x80)
        return std::nullopt;

      value = (value << 6U) | (next & 0x3fU);
    }
    if ((length == 3 && value < 0x800) || (length == 4 && value < 0x10000) ||
        (value >= 0xd800 && value <= 0xdfff) || value > 0x10ffff) {
      return std::nullopt;
    }

    result.push_back({value, i});
    i += length;
  }

  return result;
}

// Unicode 16.0 properties used by the legacy Python 3.14 reader.
bool whitespace(char32_t value) {
  constexpr std::array values{
      char32_t{0x9},    char32_t{0xa},    char32_t{0xb},    char32_t{0xc},
      char32_t{0xd},    char32_t{0x1c},   char32_t{0x1d},   char32_t{0x1e},
      char32_t{0x1f},   char32_t{0x20},   char32_t{0x85},   char32_t{0xa0},
      char32_t{0x1680}, char32_t{0x2000}, char32_t{0x2001}, char32_t{0x2002},
      char32_t{0x2003}, char32_t{0x2004}, char32_t{0x2005}, char32_t{0x2006},
      char32_t{0x2007}, char32_t{0x2008}, char32_t{0x2009}, char32_t{0x200a},
      char32_t{0x2028}, char32_t{0x2029}, char32_t{0x202f}, char32_t{0x205f},
      char32_t{0x3000}};

  return std::ranges::find(values, value) != values.end();
}

int decimal_digit(char32_t value) {
  constexpr std::array starts{
      char32_t{0x30},    char32_t{0x660},   char32_t{0x6f0},
      char32_t{0x7c0},   char32_t{0x966},   char32_t{0x9e6},
      char32_t{0xa66},   char32_t{0xae6},   char32_t{0xb66},
      char32_t{0xbe6},   char32_t{0xc66},   char32_t{0xce6},
      char32_t{0xd66},   char32_t{0xde6},   char32_t{0xe50},
      char32_t{0xed0},   char32_t{0xf20},   char32_t{0x1040},
      char32_t{0x1090},  char32_t{0x17e0},  char32_t{0x1810},
      char32_t{0x1946},  char32_t{0x19d0},  char32_t{0x1a80},
      char32_t{0x1a90},  char32_t{0x1b50},  char32_t{0x1bb0},
      char32_t{0x1c40},  char32_t{0x1c50},  char32_t{0xa620},
      char32_t{0xa8d0},  char32_t{0xa900},  char32_t{0xa9d0},
      char32_t{0xa9f0},  char32_t{0xaa50},  char32_t{0xabf0},
      char32_t{0xff10},  char32_t{0x104a0}, char32_t{0x10d30},
      char32_t{0x10d40}, char32_t{0x11066}, char32_t{0x110f0},
      char32_t{0x11136}, char32_t{0x111d0}, char32_t{0x112f0},
      char32_t{0x11450}, char32_t{0x114d0}, char32_t{0x11650},
      char32_t{0x116c0}, char32_t{0x116d0}, char32_t{0x116da},
      char32_t{0x11730}, char32_t{0x118e0}, char32_t{0x11950},
      char32_t{0x11bf0}, char32_t{0x11c50}, char32_t{0x11d50},
      char32_t{0x11da0}, char32_t{0x11f50}, char32_t{0x16130},
      char32_t{0x16a60}, char32_t{0x16ac0}, char32_t{0x16b50},
      char32_t{0x16d70}, char32_t{0x1ccf0}, char32_t{0x1d7ce},
      char32_t{0x1d7d8}, char32_t{0x1d7e2}, char32_t{0x1d7ec},
      char32_t{0x1d7f6}, char32_t{0x1e140}, char32_t{0x1e2f0},
      char32_t{0x1e4f0}, char32_t{0x1e5f1}, char32_t{0x1e950},
      char32_t{0x1fbf0}};
  for (const auto start : starts) {
    if (value >= start && value < start + 10)
      return static_cast<int>(value - start);
  }

  return -1;
}

bool line_break(char32_t value) {
  return value == U'\n' || value == U'\r' || value == U'\v' || value == U'\f' ||
         (value >= 0x1c && value <= 0x1e) || value == 0x85 || value == 0x2028 ||
         value == 0x2029;
}

struct decimal {
  std::string digits;
  int exponent;
};

std::string strip(const std::string &value) {
  const auto first = value.find_first_not_of('0');

  return first == std::string::npos ? "0" : value.substr(first);
}

std::optional<decimal> parse_decimal(std::string_view text) {
  const auto dot = text.find('.');
  const auto integer = dot == text.npos ? text : text.substr(0, dot);
  const auto fraction =
      dot == text.npos ? std::string_view{} : text.substr(dot + 1);

  const auto all_digits = [](std::string_view value) {
    return std::ranges::all_of(value,
                               [](char c) { return c >= '0' && c <= '9'; });
  };
  if (integer.empty() || integer.size() > 30 || !all_digits(integer) ||
      (dot != text.npos &&
       (fraction.empty() || fraction.size() > 9 || !all_digits(fraction)))) {
    return std::nullopt;
  }

  return decimal{strip(std::string(integer) + std::string(fraction)),
                 -static_cast<int>(fraction.size())};
}

std::string increment(std::string value) {
  for (auto it = value.rbegin(); it != value.rend(); ++it) {
    if (*it != '9') {
      ++*it;

      return value;
    }

    *it = '0';
  }

  return "1" + value;
}

void round_context(decimal &number) {
  if (number.digits.size() <= 28)
    return;

  const auto removed = number.digits.size() - 28;
  const auto next = number.digits[28];
  const bool rest =
      number.digits.find_first_not_of('0', 29) != std::string::npos;
  number.digits.resize(28);
  number.exponent += static_cast<int>(removed);

  if (next > '5' ||
      (next == '5' && (rest || (number.digits.back() - '0') % 2))) {
    number.digits = increment(number.digits);

    if (number.digits.size() > 28) {
      number.digits.pop_back();
      ++number.exponent;
    }
  }
}

int compare(std::string_view left, std::string_view right) {
  if (left.size() != right.size())
    return left.size() < right.size() ? -1 : 1;

  return left.compare(right);
}

std::string subtract(std::string left, std::string_view right) {
  int borrow = 0;

  auto j = right.size();

  for (auto i = left.size(); i > 0; --i) {
    int digit = left[i - 1] - '0' - borrow;
    if (j)
      digit -= right[--j] - '0';

    borrow = digit < 0;
    if (borrow)
      digit += 10;

    left[i - 1] = static_cast<char>('0' + digit);
  }

  return strip(left);
}

std::string format(const decimal &value) {
  const int adjusted =
      static_cast<int>(value.digits.size()) + value.exponent - 1;
  if (value.exponent <= 0 && adjusted >= -6) {
    const int point = static_cast<int>(value.digits.size()) + value.exponent;
    if (point <= 0)
      return "0." + std::string(static_cast<std::size_t>(-point), '0') +
             value.digits;
    if (point == static_cast<int>(value.digits.size()))
      return value.digits;

    return value.digits.substr(0, static_cast<std::size_t>(point)) + "." +
           value.digits.substr(static_cast<std::size_t>(point));
  }

  auto result = value.digits.substr(0, 1);
  if (value.digits.size() > 1)
    result += "." + value.digits.substr(1);

  result += 'E';
  if (adjusted >= 0)
    result += '+';

  return result + std::to_string(adjusted);
}

decimal divide(decimal numerator, const decimal &denominator) {
  const int preferred = numerator.exponent - denominator.exponent;
  if (numerator.digits == "0")
    return {"0", preferred};

  std::string remainder = "0";

  std::string quotient;

  int fractional = 0;

  bool started = false;

  std::size_t position = 0;
  while (quotient.size() < 29) {
    if (position < numerator.digits.size()) {
      remainder += numerator.digits[position++];
      remainder = strip(remainder);
    } else {
      remainder += '0';
      remainder = strip(remainder);
      ++fractional;
    }

    int digit = 0;

    while (compare(remainder, denominator.digits) >= 0) {
      remainder = subtract(remainder, denominator.digits);
      ++digit;
    }

    if (digit || started) {
      quotient += static_cast<char>('0' + digit);
      started = true;
    }

    if (position == numerator.digits.size() && remainder == "0")
      break;
  }

  decimal result{quotient, preferred - fractional};

  if (result.digits.size() > 28) {
    const auto guard = result.digits.back();
    result.digits.pop_back();

    ++result.exponent;

    if (guard > '5' || (guard == '5' && (remainder != "0" ||
                                         (result.digits.back() - '0') % 2))) {
      result.digits = increment(result.digits);
      if (result.digits.size() > 28) {
        result.digits.pop_back();

        ++result.exponent;
      }
    }
  } else {
    while (result.digits.size() > 1 && result.digits.back() == '0' &&
           result.exponent < preferred) {
      result.digits.pop_back();

      ++result.exponent;
    }
  }

  return result;
}

std::optional<std::string> integer(std::string_view text) {
  const auto decoded = decode(text);
  if (!decoded)
    return std::nullopt;

  std::size_t first = 0;

  auto last = decoded->size();
  while (first < last && whitespace(decoded->at(first).value))
    ++first;
  while (first < last && whitespace(decoded->at(last - 1).value))
    --last;

  bool negative = false;
  if (first < last &&
      (decoded->at(first).value == U'+' || decoded->at(first).value == U'-')) {
    negative = decoded->at(first).value == U'-';
    ++first;
  }

  std::string digits;

  bool previous_digit = false;

  for (; first < last; ++first) {
    const auto c = decoded->at(first).value;

    const auto digit = decimal_digit(c);
    if (digit >= 0) {
      digits += static_cast<char>('0' + digit);
      previous_digit = true;
    } else if (c == U'_' && previous_digit) {
      previous_digit = false;
    } else {
      return std::nullopt;
    }
  }

  if (!previous_digit || digits.size() > 4300)
    return std::nullopt;

  digits = strip(digits);
  if (negative && digits != "0")
    return std::nullopt;

  return digits;
}

std::string invalid(std::string_view reason) {
  return json(
             {{"schema_version", 1}, {"status", "invalid"}, {"reason", reason}})
             .dump() +
         '\n';
}

} // namespace

std::string read_stat_capture(const std::filesystem::path &path) {
  std::ifstream input(path);
  if (!input) {
    return json({{"schema_version", 1},
                 {"status", "unavailable"},
                 {"reason", "missing-stat-output"}})
               .dump() +
           '\n';
  }

  std::string content;

  try {
    content.assign(std::istreambuf_iterator<char>{input}, {});
  } catch (const std::ios_base::failure &) {
    return json({{"schema_version", 1},
                 {"status", "unavailable"},
                 {"reason", "missing-stat-output"}})
               .dump() +
           '\n';
  }

  if (input.bad()) {
    return json({{"schema_version", 1},
                 {"status", "unavailable"},
                 {"reason", "missing-stat-output"}})
               .dump() +
           '\n';
  }

  const auto points = decode(content);
  if (!points) {
    return json({{"schema_version", 1},
                 {"status", "unavailable"},
                 {"reason", "missing-stat-output"}})
               .dump() +
           '\n';
  }

  std::vector<std::string> lines;

  std::size_t start = 0;

  for (std::size_t i = 0; i < points->size(); ++i) {
    if (!line_break(points->at(i).value))
      continue;

    const auto end = points->at(i).offset;
    lines.push_back(content.substr(start, end - start));

    if (points->at(i).value == U'\r' && i + 1 < points->size() &&
        points->at(i + 1).value == U'\n')
      ++i;

    start = i + 1 < points->size() ? points->at(i + 1).offset : content.size();
  }

  if (start < content.size())
    lines.push_back(content.substr(start));

  std::vector<std::string> counters;

  bool available = false;

  for (const auto &line : lines) {
    const auto characters = decode(line);
    if (!characters) {
      return json({{"schema_version", 1},
                   {"status", "unavailable"},
                   {"reason", "missing-stat-output"}})
                 .dump() +
             '\n';
    }

    std::size_t first = 0;
    while (first < characters->size() &&
           whitespace(characters->at(first).value))
      ++first;
    if (line.empty() ||
        (first < characters->size() && characters->at(first).value == U'#'))
      continue;

    std::vector<std::string> fields;

    std::size_t start = 0;

    for (std::size_t pos = 0; pos <= line.size(); ++pos) {
      if (pos == line.size() || line[pos] == ';') {
        fields.push_back(line.substr(start, pos - start));
        start = pos + 1;
      }
    }

    if (fields.size() < 5)
      return invalid("malformed-stat-output");

    json counter = {{"event", fields[2]},
                    {"unit", fields[1].empty() ? "count" : fields[1]}};
    if (fields[0] == "<not counted>" || fields[0] == "<not supported>") {
      counter["status"] = "unavailable";
      counter["reason"] =
          fields[0] == "<not counted>" ? "not-counted" : "not-supported";
      counters.push_back(counter.dump());

      continue;
    }

    auto raw = parse_decimal(fields[0]);
    const auto percent = parse_decimal(fields[4]);

    const auto running = integer(fields[3]);
    if (!raw || !percent || !running ||
        compare(percent->digits, "100" + std::string(static_cast<std::size_t>(
                                                         -percent->exponent),
                                                     '0')) > 0) {
      return invalid("malformed-stat-counter");
    }

    counter["raw_decimal"] = format(*raw);
    counter["reported_running_percent"] = format(*percent);
    counter["running_ns"] = "__running__";

    if (percent->digits != "0" && *running != "0") {
      if (raw->digits != "0")
        raw->digits += "00";

      round_context(*raw);

      counter["status"] = "available";
      counter["scaled_estimate_decimal"] = format(divide(*raw, *percent));
      available = true;
    } else {
      counter["status"] = "unavailable";
      counter["reason"] = "counter-did-not-run";
    }

    auto serialized = counter.dump();

    const std::string marker = "\"running_ns\":\"__running__\"";
    serialized.replace(serialized.find(marker), marker.size(),
                       "\"running_ns\":" + *running);
    counters.push_back(std::move(serialized));
  }

  auto result =
      std::string("{\"schema_version\":1,\"status\":\"") +
      (available ? "available\",\"scope\":\"command\""
                 : "unavailable\",\"reason\":\"no-observed-counters\"") +
      ",\"counters\":[";

  for (std::size_t i = 0; i < counters.size(); ++i) {
    if (i)
      result += ',';

    result += counters[i];
  }

  return result + "]}\n";
}

} // namespace flow::bench::profiling
