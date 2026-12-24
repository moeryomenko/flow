#include <boost/ut.hpp>
#include <fstream>
#include <nlohmann/json.hpp>
#include <string_view>

int main(int argc, char **argv) {
  if (argc != 3) {
    return 2;
  }
  using namespace boost::ut;
  const std::string_view mode = argv[2];
  if (mode == "1") {
    "instrumented packages carry a diagnostic-only identity"_test = [argv] {
      std::ifstream input(argv[1]);
      expect(fatal(static_cast<bool>(input)));

      const auto metadata = nlohmann::json::parse(input, nullptr, false);

      expect(fatal(metadata.is_object()));
      expect(metadata.at("schema_version") == 0);
      expect(metadata.at("diagnostic_only") == "PERF-OBS-02");

      const auto &eligible = metadata.at("release_eligible");

      expect(eligible.is_boolean() && eligible == false);
    };
  } else {
    "ordinary packages carry the release identity schema"_test = [argv] {
      std::ifstream input(argv[1]);
      expect(fatal(static_cast<bool>(input)));

      const auto metadata = nlohmann::json::parse(input, nullptr, false);

      expect(fatal(metadata.is_object()));
      expect(metadata.at("schema_version") == 1);
      expect(!metadata.contains("diagnostic_only"));
    };
  }

  return cfg<override>.run();
}
