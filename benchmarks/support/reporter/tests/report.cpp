#include "report.hpp"

#include <boost/ut.hpp>

#include <fstream>
#include <limits>
#include <random>
#include <sstream>

using namespace flow::bench;

int main(int argc, char **argv) {
  if (argc != 2)
    return 2;
  using namespace boost::ut;
  auto sample = [](double x) {
    return dataset{
        {"a", {"ns", "host", goal::lower, std::vector<double>(12, x)}}};
  };
  auto a = sample(100), b = sample(120);

  "latency"_test = [&] {
    auto r = compare(a, b);

    expect(eq(r.exit_code, 0));
    expect(r.rows.front().status == "REGRESSED");
    expect(eq(r.rows.front().delta, 20.0));
    expect(eq(compare(a, sample(105)).exit_code, 0));
  };

  "throughput"_test = [&] {
    auto x = a, y = b;
    x.at("a").direction = y.at("a").direction = goal::higher;
    expect(compare(x, y).rows[0].status == "IMPROVED");
    expect(compare(y, x).rows[0].status == "REGRESSED");
  };

  "missing and new"_test = [&] {
    expect(compare(a, {}).rows[0].status == "MISSING");
    expect(compare({}, b).rows[0].status == "NEW");
  };

  "zero baselines retain counts without a percentage"_test = [&] {
    auto zero = compare(sample(0), b);

    expect(eq(zero.exit_code, 0));
    expect(zero.rows[0].status == "INCONCLUSIVE");
    expect(!zero.rows[0].measured);
    expect(!zero.rows[0].reason.empty());
    expect(compare(sample(0), sample(0)).rows[0].status == "UNCHANGED");

    auto mixed = a;
    mixed.at("a").samples.front() = 0;
    auto result = compare(mixed, b);
    expect(result.rows[0].measured);
    expect(!result.rows[0].has_interval);
  };

  "invalid samples"_test = [&] {
    auto invalid = b;
    invalid.at("a").samples[0] = std::numeric_limits<double>::quiet_NaN();
    auto nonfinite = compare(a, invalid);

    expect(nonfinite.rows[0].status == "INVALID");
    expect(!nonfinite.rows[0].reason.empty());
    invalid.at("a").samples[0] = -1;
    expect(!compare(a, invalid).rows[0].reason.empty());

    auto overflow = compare(sample(std::numeric_limits<double>::min()),
                            sample(std::numeric_limits<double>::max()));
    expect(overflow.rows[0].status == "INVALID");
    expect(!overflow.rows[0].reason.empty());
  };

  "environment"_test = [&] {
    auto x = a;
    x.at("a").environment = "other";
    expect(compare(x, b).rows[0].status == "INCOMPATIBLE");
  };

  "small samples retain the observed change"_test = [&] {
    auto x = a;
    x.at("a").samples.resize(2);
    auto result = compare(x, b);

    expect(result.rows[0].has_interval);
    expect(eq(result.rows[0].delta, 20.0));

    x.at("a").samples.resize(1);
    result = compare(x, b);

    expect(eq(result.exit_code, 0));
    expect(result.rows[0].status == "INCONCLUSIVE");
    expect(!result.rows[0].reason.empty());
    expect(result.rows[0].measured);
    expect(!result.rows[0].has_interval);
    expect(render(result, format::json).contains("\"delta_pct\":20"));
    expect(render(result, format::json).contains("\"ci95_pct\":null"));
    expect(!render(result, format::json).contains("threshold_pct"));
  };

  "paired blocks and configurable threshold"_test = [&] {
    auto x = a, y = b;

    for (int i = 0; i < 12; ++i) {
      x.at("a").blocks.push_back(std::to_string(i));
      y.at("a").blocks.insert(y.at("a").blocks.begin(), std::to_string(i));
      x.at("a").block_orders.push_back(i % 2 ? "AB" : "BA");
      y.at("a").block_orders.insert(y.at("a").block_orders.begin(),
                                    i % 2 ? "AB" : "BA");
    }
    comparison_options options;
    options.method = bootstrap::paired;
    options.seed = 123;
    options.threshold_pct = 25;
    expect(compare(x, y, options).rows[0].status == "UNCHANGED");
    expect(eq(render(compare(x, y, options), format::json),
              render(compare(x, y, options), format::json)));
    for (int i = 0; i < 12; ++i) {
      x.at("a").samples[i] = 100. * (i + 1);
      y.at("a").samples[11 - i] = 120. * (i + 1);
    }
    options.threshold_pct = 5;
    auto paired = compare(x, y, options);

    expect(paired.rows[0].status == "REGRESSED");
    expect(paired.rows[0].low > 19.9 && paired.rows[0].high < 20.1);
    y.at("a").blocks[0] = y.at("a").blocks[1];
    expect(compare(x, y, options).rows[0].status == "INVALID");
  };

  "compatibility fields"_test = [&] {
    auto x = a;
    x.at("a").compatibility["cpu"] = "different";
    auto result = compare(x, b);

    expect(result.rows[0].status == "INCOMPATIBLE");
    expect(result.rows[0].reason.contains("cpu"));
  };

  "versioned JSON and atomic baseline"_test = [&, fixture_path = argv[1]] {
    std::ifstream fixture(fixture_path);
    auto parsed = read_json(fixture);

    expect(fatal(parsed.has_value()));

    auto input = std::move(*parsed);
    input.measurements.clear();
    input.profiles.clear();
    input.metadata["revision"] = {"abc", ""};
    input.metadata["run_id"] = {"run", ""};
    input.metadata["build_id"] = {"build", ""};
    input.metadata["governor"] = {std::nullopt, "unavailable"};
    auto measurement = a.at("a");
    measurement.case_id = "case";
    measurement.metric_id = "wall_ns_op";
    measurement.lost_samples = 0;

    for (int i = 0; i < 12; ++i)
      measurement.process_ids.push_back("base-" + std::to_string(i));
    measurement.shape = {1, 1, 8, 1024, 17};
    input.measurements.emplace("case/wall", measurement);
    input.profiles.push_back({"samply", "profiles/cpu.json", "recorded", "",
                              "run", "case", "build", 17});
    auto encoded = write_json(input);

    expect(encoded.has_value());
    if (!encoded)
      return;
    std::istringstream stream(*encoded);
    auto decoded = read_json(stream);

    expect(decoded.has_value());
    if (!decoded)
      return;
    expect(decoded->measurements.at("case/wall").shape == measurement.shape);
    expect(
        eq(decoded->profiles.front().path, std::string("profiles/cpu.json")));
    expect(eq(*write_json(*decoded), *encoded));

    auto other = *decoded;

    for (auto &[key, value] : input.metadata)
      value = {"same", ""};
    input.metadata["run_id"] = {"run", ""};
    input.metadata["build_id"] = {"build", ""};
    input.metadata["profiling_mode"] = {"none", ""};
    other.metadata = input.metadata;
    other.metadata["revision"] = {"different", ""};
    other.metadata["dirty"] = {"true", ""};

    for (int i = 0; i < 12; ++i)
      other.measurements.begin()->second.process_ids[i] =
          "current-" + std::to_string(i);
    auto comparison = compare(input, other);

    expect(eq(comparison.exit_code, 0));

    auto html = render(comparison, format::html);

    expect(html.contains("<script>"));
    expect(html.contains("profiles/cpu.json"));

    auto geometry_mismatch = other;
    geometry_mismatch.measurements.begin()->second.shape.flow_workers = 4;
    auto mismatch_report = compare(input, geometry_mismatch);

    expect(mismatch_report.rows[0].status == "INCOMPATIBLE");
    expect(mismatch_report.rows[0].reason.contains("geometry"));

    auto percentile = input;
    auto &tail = percentile.measurements.begin()->second;
    tail.metric_id = "p99";
    expect(!write_json(percentile).has_value());
    tail.origin = measurement_origin::latency_samples;
    tail.populations.assign(tail.samples.size(), 99);
    expect(!write_json(percentile).has_value());
    tail.populations.assign(tail.samples.size(), 100);
    tail.latency_observations.assign(tail.samples.size(),
                                     std::vector<double>(100, 100));
    expect(write_json(percentile).has_value());
    tail.origin = measurement_origin::compatible_histogram;
    tail.compatibility["histogram_schema"] = "upper-bounds-v1";
    tail.histograms.assign(tail.samples.size(), histogram{{50, 100}, {50, 50}});
    expect(write_json(percentile).has_value());
    tail.histograms[0].counts[0] = 49;
    expect(!write_json(percentile).has_value());
    other.measurements.begin()->second.lost_samples = 3;
    expect(eq(compare(input, other).exit_code, 2));
    other.profiles.front().path = "javascript:alert(1)";
    expect(!write_json(other).has_value());

    auto reordered = *decoded;
    reordered.measurements.emplace(
        "different-key", reordered.measurements.extract("case/wall").mapped());
    // Missing environment evidence is deliberately blocking even for identical
    // data.
    expect(eq(compare(*decoded, reordered).exit_code, 2));
    reordered.measurements.emplace("duplicate",
                                   reordered.measurements.begin()->second);
    expect(!write_json(reordered).has_value());

    auto filename = std::string("flow-reporter-baseline-test-");
    filename += std::to_string(std::random_device{}());
    filename += ".json";
    auto path = std::filesystem::current_path() / filename;
    std::error_code ec;
    expect(save_baseline(path, input).has_value());
    expect(!save_baseline(path, input).has_value());
    std::ifstream saved(path);
    expect(read_json(saved).has_value());
    std::filesystem::remove(path, ec);
  };

  "reject corrupt JSON"_test = [] {
    constexpr auto unknown_version =
        R"({"schema_version":2,)"
        R"("metadata":{},"measurements":{},"profiles":[]})";
    constexpr auto duplicate_key =
        R"({"schema_version":1,"schema_version":1,)"
        R"("metadata":{},"measurements":{},"profiles":[]})";
    for (const auto *text : {"{}", unknown_version, duplicate_key}) {
      std::istringstream stream(text);
      expect(!read_json(stream).has_value());
    }
  };

  "read versioned fixture"_test = [path = argv[1]] {
    std::ifstream input(path);
    auto fixture = read_json(input);

    expect(fixture.has_value());
    if (fixture)
      expect(eq(fixture->measurements.size(), std::size_t(1)));
  };

  "epochs do not establish process significance"_test = [&] {
    auto x = a;
    x.at("a").kind = observation_kind::epoch;
    expect(compare(x, b).rows[0].status == "INCONCLUSIVE");
  };

  "only an explicit threshold changes classification"_test = [&] {
    expect(compare(a, sample(95)).rows[0].status == "IMPROVED");
    expect(compare(a, sample(94)).rows[0].status == "IMPROVED");
    expect(compare(a, sample(106)).rows[0].status == "REGRESSED");

    comparison_options options;
    options.threshold_pct = 5;
    expect(compare(a, sample(95), options).rows[0].status == "UNCHANGED");
    options.rounds = 0;
    expect(eq(compare(a, b, options).exit_code, 2));
  };

  "malformed"_test = [] {
    for (auto s : {"", "a ns lower h nan", "a ns lower h -1",
                   "a ns lower h 1\na ns lower h 2", "a ns lower h 3bad"}) {
      std::istringstream input(s);
      expect(!read(input).has_value()) << s;
    }
  };

  "escaping"_test = [] {
    std::istringstream input("a<| ns lower h 3");
    auto x = read(input);

    expect(x.has_value());
    if (!x)
      return;
    expect(render(compare(*x, *x), format::html).contains("&lt;"));
    expect(render(compare(*x, *x), format::markdown).contains("&#124;"));
  };

  return cfg<override>.run();
}
