#pragma once

#include <filesystem>
#include <nlohmann/json_fwd.hpp>
#include <string>
#include <vector>

namespace flow::bench::perf_obs02 {

struct observation {
  int exit_code;
  std::string output;
  std::string diagnostic;

  [[nodiscard]] nlohmann::json receipt(int expected_exit) const;
};

class fixture {
public:
  explicit fixture(std::string binary);
  fixture(const fixture &) = delete;
  fixture &operator=(const fixture &) = delete;
  ~fixture();

  [[nodiscard]] observation invoke(std::vector<std::string> arguments) const;

private:
  std::string binary_;
  std::filesystem::path directory_;
};

} // namespace flow::bench::perf_obs02
