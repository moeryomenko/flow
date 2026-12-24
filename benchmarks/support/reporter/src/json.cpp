#include "report.hpp"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <limits>
#include <random>
#include <set>

namespace flow::bench {
namespace {

using json = nlohmann::json;

void keys(const json &j, std::initializer_list<const char *> required) {
  if (!j.is_object() || j.size() != required.size())
    throw std::runtime_error("unexpected object fields");
  for (auto key : required)
    if (!j.contains(key))
      throw std::runtime_error(std::string("missing field: ") + key);
}

std::string kind_name(observation_kind k) {
  switch (k) {
  case observation_kind::process:
    return "process";
  case observation_kind::epoch:
    return "epoch";
  case observation_kind::engine_repeat:
    return "engine_repeat";
  case observation_kind::aggregate:
    return "aggregate";
  }

  throw std::runtime_error("invalid observation kind");
}

observation_kind parse_kind(const std::string &s) {
  if (s == "process")
    return observation_kind::process;

  if (s == "epoch")
    return observation_kind::epoch;

  if (s == "engine_repeat")
    return observation_kind::engine_repeat;

  if (s == "aggregate")
    return observation_kind::aggregate;

  throw std::runtime_error("unknown observation kind");
}

std::string origin_name(measurement_origin origin) {
  switch (origin) {
  case measurement_origin::direct:
    return "direct";
  case measurement_origin::latency_samples:
    return "latency_samples";
  case measurement_origin::compatible_histogram:
    return "compatible_histogram";
  }

  throw std::runtime_error("invalid measurement origin");
}

measurement_origin parse_origin(const std::string &s) {
  if (s == "direct")
    return measurement_origin::direct;

  if (s == "latency_samples")
    return measurement_origin::latency_samples;

  if (s == "compatible_histogram")
    return measurement_origin::compatible_histogram;

  throw std::runtime_error("invalid measurement origin");
}

json encode(const run &r) {
  if (r.schema_version != 1)
    throw std::runtime_error("unknown schema version");

  json j = {{"schema_version", 1},
            {"metadata", json::object()},
            {"measurements", json::object()},
            {"profiles", json::array()}};

  if (r.measurements.empty())
    throw std::runtime_error("empty measurements");

  for (auto key : {"run_id",
                   "build_id",
                   "revision",
                   "dirty",
                   "toolchain",
                   "stl",
                   "flags",
                   "flow_profile",
                   "backend",
                   "backend_version",
                   "cpu",
                   "topology",
                   "smt",
                   "affinity",
                   "governor",
                   "kernel",
                   "allocator",
                   "workload_hash",
                   "profiling_mode",
                   "clock"})
    if (!r.metadata.contains(key))
      throw std::runtime_error(std::string("missing metadata: ") + key);

  for (const auto &[k, v] : r.metadata) {
    if (k.empty() || (!v.value && v.reason.empty()))
      throw std::runtime_error("missing metadata reason");

    j["metadata"][k] = {{"value", v.value ? json(*v.value) : json(nullptr)},
                        {"reason", v.reason}};
  }

  std::set<std::string> identities;

  for (const auto &[k, s] : r.measurements) {
    if (k.empty() || s.case_id.empty() || s.metric_id.empty() ||
        s.unit.empty() || s.direction == goal::unspecified ||
        (s.samples.empty() && s.unavailable_reason.empty()) ||
        (!s.samples.empty() && !s.unavailable_reason.empty()) ||
        (!s.lost_samples && s.loss_reason.empty()))
      throw std::runtime_error("incomplete measurement");
    if ((s.metric_id == "cycles/op" || s.metric_id == "instructions/op" ||
         s.metric_id == "IPC" || s.metric_id == "cache_misses" ||
         s.metric_id == "branch_misses") &&
        s.counter_scope.empty())
      throw std::runtime_error("counter measurement requires scope");

    for (double value : s.samples)
      if (!std::isfinite(value) || value < 0)
        throw std::runtime_error("invalid sample");

    for (const auto &observation : s.latency_observations)
      for (double value : observation)
        if (!std::isfinite(value) || value < 0)
          throw std::runtime_error("invalid raw latency");

    for (const auto &h : s.histograms)
      for (double value : h.upper_bounds)
        if (!std::isfinite(value) || value < 0)
          throw std::runtime_error("invalid histogram bound");

    if ((!s.blocks.empty() && s.blocks.size() != s.samples.size()) ||
        (!s.block_orders.empty() &&
         s.block_orders.size() != s.samples.size()) ||
        s.blocks.size() != s.block_orders.size())
      throw std::runtime_error("invalid blocks");
    for (const auto &order : s.block_orders)
      if (order != "AB" && order != "BA")
        throw std::runtime_error("invalid block order");

    if (s.kind == observation_kind::process && !s.samples.empty()) {
      if (s.process_ids.size() != s.samples.size())
        throw std::runtime_error("process IDs required");

      std::set<std::string> ids;
      for (const auto &id : s.process_ids)
        if (id.empty() || !ids.insert(id).second)
          throw std::runtime_error("empty or duplicate process ID");
    } else if (!s.process_ids.empty()) {
      throw std::runtime_error("process IDs require process observations");
    }

    std::uint64_t minimum = 0;
    if (s.metric_id == "p50")
      minimum = 2;
    if (s.metric_id == "p95")
      minimum = 20;
    if (s.metric_id == "p99")
      minimum = 100;
    if (s.metric_id == "p99.9")
      minimum = 1000;
    if (s.metric_id == "max")
      minimum = 1;

    if (minimum && !s.samples.empty()) {
      if (s.origin == measurement_origin::direct ||
          s.populations.size() != s.samples.size())
        throw std::runtime_error("percentile requires latency populations");
      if (s.origin == measurement_origin::compatible_histogram &&
          !s.compatibility.contains("histogram_schema"))
        throw std::runtime_error("missing histogram schema");
      if (s.origin == measurement_origin::compatible_histogram &&
          s.metric_id == "max")
        throw std::runtime_error("histogram does not establish exact maximum");
      if (s.origin == measurement_origin::latency_samples &&
          s.latency_observations.size() != s.samples.size())
        throw std::runtime_error("missing raw latency observations");
      if (s.origin == measurement_origin::compatible_histogram &&
          s.histograms.size() != s.samples.size())
        throw std::runtime_error("missing raw histograms");

      for (auto population : s.populations)
        if (population < minimum)
          throw std::runtime_error("insufficient latency population");

      const std::uint64_t numerator = s.metric_id == "p50"     ? 500
                                      : s.metric_id == "p95"   ? 950
                                      : s.metric_id == "p99"   ? 990
                                      : s.metric_id == "p99.9" ? 999
                                                               : 1000;
      auto rank_of = [numerator](std::uint64_t n) {
        return (n / 1000) * numerator + ((n % 1000) * numerator + 999) / 1000;
      };

      for (std::size_t i = 0; i < s.samples.size(); ++i) {
        if (s.origin == measurement_origin::compatible_histogram) {
          const auto &h = s.histograms[i];
          if (i && h.upper_bounds != s.histograms.front().upper_bounds)
            throw std::runtime_error("incompatible histogram bounds");

          if (h.counts.empty() || h.counts.size() != h.upper_bounds.size())
            throw std::runtime_error("invalid histogram bins");

          std::uint64_t total = 0, selected = 0;

          auto rank = rank_of(s.populations[i]);

          double estimate = 0;

          for (std::size_t bin = 0; bin < h.counts.size(); ++bin) {
            if (!std::isfinite(h.upper_bounds[bin]) ||
                h.upper_bounds[bin] < 0 ||
                (bin && h.upper_bounds[bin] <= h.upper_bounds[bin - 1]) ||
                h.counts[bin] >
                    std::numeric_limits<std::uint64_t>::max() - total)
              throw std::runtime_error("invalid histogram bin");

            total += h.counts[bin];
            if (!selected && total >= rank) {
              selected = 1;
              estimate = h.upper_bounds[bin];
            }
          }

          if (total != s.populations[i] || !selected ||
              estimate != s.samples[i])
            throw std::runtime_error(
                "histogram population or percentile mismatch");

          continue;
        }

        auto values = s.latency_observations[i];
        if (values.size() != s.populations[i])
          throw std::runtime_error("latency population mismatch");
        for (auto value : values)
          if (!std::isfinite(value) || value < 0)
            throw std::runtime_error("invalid raw latency");

        std::ranges::sort(values);

        auto rank = static_cast<std::size_t>(rank_of(values.size()) - 1);
        if (values[rank] != s.samples[i])
          throw std::runtime_error("latency percentile mismatch");
      }
    }

    if (!identities.insert(stable_key(s)).second)
      throw std::runtime_error("duplicate measurement identity");

    json histograms = json::array();
    for (const auto &h : s.histograms)
      histograms.push_back(
          {{"upper_bounds", h.upper_bounds}, {"counts", h.counts}});

    j["measurements"][k] = {
        {"case_id", s.case_id},
        {"metric_id", s.metric_id},
        {"unit", s.unit},
        {"environment", s.environment},
        {"direction", s.direction == goal::lower ? "lower" : "higher"},
        {"samples", s.samples},
        {"blocks", s.blocks},
        {"block_orders", s.block_orders},
        {"process_ids", s.process_ids},
        {"compatibility", s.compatibility},
        {"counter_scope", s.counter_scope},
        {"unavailable_reason", s.unavailable_reason},
        {"lost_samples",
         s.lost_samples ? json(*s.lost_samples) : json(nullptr)},
        {"loss_reason", s.loss_reason},
        {"origin", origin_name(s.origin)},
        {"populations", s.populations},
        {"latency_observations", s.latency_observations},
        {"histograms", histograms},
        {"kind", kind_name(s.kind)},
        {"geometry",
         {{"batch", s.shape.batch},
          {"driver_threads", s.shape.driver_threads},
          {"flow_workers", s.shape.flow_workers},
          {"workload_size", s.shape.workload_size},
          {"seed", s.shape.seed}}}};
  }

  for (const auto &p : r.profiles) {
    const std::filesystem::path path(p.path);
    if (p.tool.empty() ||
        (p.status != "recorded" && p.status != "unavailable" &&
         p.status != "failed" && p.status != "incomplete") ||
        path.is_absolute() || p.path.contains(':') || p.path.contains('\\') ||
        (p.status == "recorded" && (p.path.empty() || p.run_id.empty() ||
                                    p.case_id.empty() || p.build_id.empty())) ||
        (p.status != "recorded" && p.reason.empty()))
      throw std::runtime_error("invalid profile reference");
    for (const auto &part : path)
      if (part == "..")
        throw std::runtime_error("invalid profile path");

    if (p.status == "recorded") {
      if (r.metadata.at("run_id").value != p.run_id ||
          r.metadata.at("build_id").value != p.build_id)
        throw std::runtime_error("profile run or build mismatch");

      bool found = false;

      for (const auto &[key, measurement] : r.measurements)
        if (measurement.case_id == p.case_id &&
            measurement.shape.seed == p.seed)
          found = true;

      if (!found)
        throw std::runtime_error("profile case or seed mismatch");
    }

    json metadata = json::object();

    for (const auto &[key, value] : p.metadata) {
      if (key.empty() || (!value.value && value.reason.empty()))
        throw std::runtime_error("invalid profile metadata");

      metadata[key] = {
          {"value", value.value ? json(*value.value) : json(nullptr)},
          {"reason", value.reason}};
    }

    j["profiles"].push_back({{"tool", p.tool},
                             {"path", p.path},
                             {"status", p.status},
                             {"reason", p.reason},
                             {"run_id", p.run_id},
                             {"case_id", p.case_id},
                             {"build_id", p.build_id},
                             {"seed", p.seed},
                             {"metadata", metadata}});
  }

  return j;
}
}

std::expected<std::string, std::string> write_json(const run &r) {
  try {
    return encode(r).dump(2) + "\n";
  } catch (const std::exception &e) {
    return std::unexpected(e.what());
  }
}

std::expected<run, std::string> read_json(std::istream &in) {
  try {
    bool duplicate = false;

    std::vector<std::set<std::string>> objects;
    auto callback = [&](int, json::parse_event_t event, json &parsed) {
      if (event == json::parse_event_t::object_start)
        objects.emplace_back();
      else if (event == json::parse_event_t::object_end)
        objects.pop_back();
      else if (event == json::parse_event_t::key &&
               !objects.back().insert(parsed.get<std::string>()).second)
        duplicate = true;

      return true;
    };
    auto j = json::parse(in, callback);

    if (duplicate)
      throw std::runtime_error("duplicate JSON key");

    keys(j, {"schema_version", "metadata", "measurements", "profiles"});
    if (!j.at("schema_version").is_number_unsigned() ||
        j.at("schema_version") != 1)
      throw std::runtime_error("unknown schema version");

    run r;

    if (!j.at("metadata").is_object() || !j.at("measurements").is_object() ||
        !j.at("profiles").is_array())
      throw std::runtime_error("invalid collections");
    for (auto it = j.at("metadata").begin(); it != j.at("metadata").end();
         ++it) {
      keys(it.value(), {"value", "reason"});

      optional_value v;

      if (!it.value().at("value").is_null())
        v.value = it.value().at("value").get<std::string>();

      v.reason = it.value().at("reason").get<std::string>();
      r.metadata.emplace(it.key(), std::move(v));
    }
    for (auto it = j.at("measurements").begin();
         it != j.at("measurements").end(); ++it) {
      const auto &v = it.value();

      keys(v, {"case_id",
               "metric_id",
               "unit",
               "environment",
               "direction",
               "samples",
               "blocks",
               "block_orders",
               "process_ids",
               "compatibility",
               "kind",
               "geometry",
               "counter_scope",
               "unavailable_reason",
               "lost_samples",
               "loss_reason",
               "origin",
               "populations",
               "latency_observations",
               "histograms"});

      series s;

      s.case_id = v.at("case_id").get<std::string>();
      s.metric_id = v.at("metric_id").get<std::string>();
      s.unit = v.at("unit").get<std::string>();
      s.environment = v.at("environment").get<std::string>();

      auto direction = v.at("direction").get<std::string>();
      if (direction != "lower" && direction != "higher")
        throw std::runtime_error("invalid direction");

      s.direction = direction == "lower" ? goal::lower : goal::higher;
      s.samples = v.at("samples").get<std::vector<double>>();
      s.blocks = v.at("blocks").get<std::vector<std::string>>();
      s.block_orders = v.at("block_orders").get<std::vector<std::string>>();
      s.process_ids = v.at("process_ids").get<std::vector<std::string>>();
      s.compatibility =
          v.at("compatibility").get<std::map<std::string, std::string>>();
      s.counter_scope = v.at("counter_scope").get<std::string>();
      s.unavailable_reason = v.at("unavailable_reason").get<std::string>();

      if (!v.at("lost_samples").is_null()) {
        if (!v.at("lost_samples").is_number_unsigned())
          throw std::runtime_error("invalid lost samples");

        s.lost_samples = v.at("lost_samples").get<std::uint64_t>();
      }

      s.loss_reason = v.at("loss_reason").get<std::string>();
      s.kind = parse_kind(v.at("kind").get<std::string>());
      s.origin = parse_origin(v.at("origin").get<std::string>());

      if (!v.at("populations").is_array())
        throw std::runtime_error("invalid populations");

      for (const auto &population : v.at("populations"))
        if (!population.is_number_unsigned())
          throw std::runtime_error("invalid population");

      s.populations = v.at("populations").get<std::vector<std::uint64_t>>();
      s.latency_observations =
          v.at("latency_observations").get<std::vector<std::vector<double>>>();

      if (!v.at("histograms").is_array())
        throw std::runtime_error("invalid histograms");

      for (const auto &h : v.at("histograms")) {
        keys(h, {"upper_bounds", "counts"});

        for (const auto &count : h.at("counts"))
          if (!count.is_number_unsigned())
            throw std::runtime_error("invalid histogram count");

        s.histograms.push_back(
            {h.at("upper_bounds").get<std::vector<double>>(),
             h.at("counts").get<std::vector<std::uint64_t>>()});
      }

      auto &g = v.at("geometry");

      keys(g, {"batch", "driver_threads", "flow_workers", "workload_size",
               "seed"});

      for (auto key :
           {"batch", "driver_threads", "flow_workers", "workload_size", "seed"})
        if (!g.at(key).is_number_unsigned())
          throw std::runtime_error("invalid geometry");

      s.shape = {g.at("batch").get<std::uint64_t>(),
                 g.at("driver_threads").get<std::uint64_t>(),
                 g.at("flow_workers").get<std::uint64_t>(),
                 g.at("workload_size").get<std::uint64_t>(),
                 g.at("seed").get<std::uint64_t>()};

      r.measurements.emplace(it.key(), std::move(s));
    }
    for (const auto &p : j.at("profiles")) {
      keys(p, {"tool", "path", "status", "reason", "run_id", "case_id",
               "build_id", "seed", "metadata"});

      if (!p.at("seed").is_number_unsigned() || !p.at("metadata").is_object())
        throw std::runtime_error("invalid profile metadata");

      profile_reference profile{p.at("tool").get<std::string>(),
                                p.at("path").get<std::string>(),
                                p.at("status").get<std::string>(),
                                p.at("reason").get<std::string>(),
                                p.at("run_id").get<std::string>(),
                                p.at("case_id").get<std::string>(),
                                p.at("build_id").get<std::string>(),
                                p.at("seed").get<std::uint64_t>()};

      for (auto it = p.at("metadata").begin(); it != p.at("metadata").end();
           ++it) {
        keys(it.value(), {"value", "reason"});

        optional_value value;

        if (!it.value().at("value").is_null())
          value.value = it.value().at("value").get<std::string>();

        value.reason = it.value().at("reason").get<std::string>();
        profile.metadata.emplace(it.key(), std::move(value));
      }

      r.profiles.push_back(std::move(profile));
    }

    encode(r);

    return r;
  } catch (const std::exception &e) {
    return std::unexpected(e.what());
  }
}

std::expected<void, std::string>
save_baseline(const std::filesystem::path &path, const run &r) {
  auto content = write_json(r);
  if (!content)
    return std::unexpected(content.error());
  try {
    auto parent = path.parent_path();
    if (parent.empty())
      parent = ".";

    std::random_device random;

    std::filesystem::path dir;

    bool created = false;
    for (int i = 0; i < 32 && !created; ++i) {
      dir = parent / (".flow-baseline-" + std::to_string(random()));
      created = std::filesystem::create_directory(dir);
    }
    if (!created)
      return std::unexpected("cannot create temporary directory");

    struct cleanup {
      std::filesystem::path dir;
      ~cleanup() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
      }
    } guard{dir};
    auto temporary = dir / "baseline";
    {
      std::ofstream out(temporary, std::ios::binary);
      out << *content;

      out.close();
      if (!out)
        return std::unexpected("cannot write temporary baseline");
    }
    // Creating the destination hard link is atomic and fails if it already exists.
    std::filesystem::create_hard_link(temporary, path);

    return {};
  } catch (const std::exception &e) {
    return std::unexpected(e.what());
  }
}
}
