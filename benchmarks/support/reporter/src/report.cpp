#include "report.hpp"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <format>
#include <iomanip>
#include <nlohmann/json.hpp>
#include <numeric>
#include <random>
#include <set>
#include <sstream>

namespace flow::bench {

std::string stable_key(const series &s) {
  return nlohmann::json::array({s.case_id, s.metric_id, s.shape.batch,
                                s.shape.driver_threads, s.shape.flow_workers,
                                s.shape.workload_size, s.shape.seed})
      .dump();
}

std::expected<dataset, std::string> read(std::istream &in) {
  dataset data;

  std::string line;

  unsigned n = 0;
  while (std::getline(in, line)) {
    ++n;

    if (line.empty() || line.starts_with('#'))
      continue;

    std::istringstream s(line);

    std::string name, dir;

    series v{};

    auto bad = [&] {
      return std::unexpected(
          std::format("invalid or duplicate series, line {}", n));
    };
    if (!(s >> name >> v.unit >> dir >> v.environment) ||
        (dir != "lower" && dir != "higher") || data.contains(name))
      return bad();

    for (unsigned char c : line)
      if ((c < 32 && c != '\t' && c != '\r') || c > 126)
        return bad();

    v.direction = dir == "lower" ? goal::lower : goal::higher;
    v.case_id = name;
    v.metric_id = v.unit;

    while (s >> std::ws && !s.eof()) {
      double x;
      if (!(s >> x) || !std::isfinite(x) || x < 0)
        return bad();

      v.samples.push_back(x);
    }

    if (v.samples.empty())
      return bad();

    data.emplace(name, std::move(v));
  }

  if (!in.eof() || in.bad() || data.empty())
    return std::unexpected("empty or unreadable input");

  return data;
}

namespace {

double median(std::vector<double> x) {
  std::ranges::sort(x);

  return std::midpoint(x[(x.size() - 1) / 2], x[x.size() / 2]);
}

std::string evaluate(row &r, const comparison_options &options) {
  auto &a = r.base;
  auto &b = r.current;

  if (a.samples.empty())
    return "NEW";

  if (b.samples.empty())
    return "MISSING";

  auto valid = [](const series &s) {
    return s.samples.size() <= std::mt19937::max() &&
           std::ranges::all_of(
               s.samples, [](double x) { return std::isfinite(x) && x >= 0; });
  };
  if (!valid(a) || !valid(b)) {
    r.reason = "samples must be finite and nonnegative";

    return "INVALID";
  }

  if (a.direction == goal::unspecified || b.direction == goal::unspecified) {
    r.reason = "missing metric direction";

    return "INVALID";
  }

  if ((a.lost_samples && *a.lost_samples != 0) ||
      (b.lost_samples && *b.lost_samples != 0)) {
    r.reason = "measurement data loss";

    return "INCONCLUSIVE";
  }

  if (a.kind != observation_kind::process ||
      b.kind != observation_kind::process) {
    r.reason = "comparison requires process repetitions";

    return "INCONCLUSIVE";
  }

  if (a.environment != b.environment || a.direction != b.direction ||
      a.unit != b.unit || a.compatibility != b.compatibility ||
      a.case_id != b.case_id || a.metric_id != b.metric_id ||
      a.shape != b.shape || a.counter_scope != b.counter_scope ||
      a.origin != b.origin ||
      (a.origin == measurement_origin::compatible_histogram &&
       !a.histograms.empty() && !b.histograms.empty() &&
       a.histograms.front().upper_bounds !=
           b.histograms.front().upper_bounds)) {
    if (a.environment != b.environment)
      r.reason += "environment ";

    if (a.direction != b.direction)
      r.reason += "direction ";

    if (a.unit != b.unit)
      r.reason += "unit ";

    if (a.case_id != b.case_id)
      r.reason += "case_id ";

    if (a.metric_id != b.metric_id)
      r.reason += "metric_id ";

    if (a.shape != b.shape)
      r.reason += "geometry ";

    if (a.counter_scope != b.counter_scope)
      r.reason += "counter_scope ";

    if (a.origin != b.origin)
      r.reason += "origin ";

    if (a.origin == measurement_origin::compatible_histogram &&
        !a.histograms.empty() && !b.histograms.empty() &&
        a.histograms.front().upper_bounds != b.histograms.front().upper_bounds)
      r.reason += "histogram bounds ";

    for (const auto &[key, value] : a.compatibility)
      if (!b.compatibility.contains(key) || b.compatibility.at(key) != value)
        r.reason += key + " ";

    for (const auto &[key, value] : b.compatibility)
      if (!a.compatibility.contains(key))
        r.reason += key + " ";

    return "INCOMPATIBLE";
  }

  std::vector<double> paired_current;

  if (options.method == bootstrap::paired) {
    std::map<std::string, double> blocks;

    if (a.blocks.size() != a.samples.size() ||
        b.blocks.size() != b.samples.size() ||
        a.block_orders.size() != a.samples.size() ||
        b.block_orders.size() != b.samples.size()) {
      r.reason = "paired samples require block IDs and AB/BA order";

      return "INVALID";
    }

    std::map<std::string, std::string> orders;

    for (std::size_t i = 0; i < b.blocks.size(); ++i) {
      if (b.blocks[i].empty() ||
          (b.block_orders[i] != "AB" && b.block_orders[i] != "BA") ||
          !blocks.emplace(b.blocks[i], b.samples[i]).second) {
        r.reason = "empty or duplicate block ID";

        return "INVALID";
      }

      orders.emplace(b.blocks[i], b.block_orders[i]);
    }

    std::set<std::string> seen;

    for (std::size_t i = 0; i < a.blocks.size(); ++i) {
      const auto &id = a.blocks[i];
      if (id.empty() || !seen.insert(id).second || !blocks.contains(id) ||
          orders.at(id) != a.block_orders[i]) {
        r.reason = "unmatched or duplicate block ID";

        return "INVALID";
      }

      paired_current.push_back(blocks.at(id));
    }

    if (seen.size() != blocks.size()) {
      r.reason = "unmatched block ID";

      return "INVALID";
    }

    auto ab = std::ranges::count(a.block_orders, "AB");

    auto ba = std::ranges::count(a.block_orders, "BA");
    if (ab == 0 || ba == 0 || std::abs(ab - ba) > 1) {
      r.reason = "AB/BA order is not balanced";

      return "INVALID";
    }
  }

  const auto baseline = median(a.samples);

  const auto current = median(b.samples);

  if (baseline == 0) {
    r.reason = "zero baseline has no percentage change";
    return current == 0 ? "UNCHANGED" : "INCONCLUSIVE";
  }

  auto change = [](double x, double y) { return 100 * ((y - x) / x); };
  r.delta = change(baseline, current);

  if (!std::isfinite(r.delta)) {
    r.reason = "nonfinite percentage change";
    return "INVALID";
  }

  r.measured = true;

  if (std::min(a.samples.size(), b.samples.size()) < 2) {
    r.reason = "one observation cannot estimate uncertainty";
    return "INCONCLUSIVE";
  }

  if (std::ranges::min(a.samples) == 0) {
    r.reason = "bootstrap may draw a zero baseline";
    return "INCONCLUSIVE";
  }

  std::mt19937 gen(options.seed);
  auto index = [&](std::size_t size) {
    const auto range = static_cast<unsigned long long>(gen.max()) + 1;

    auto i = gen();
    while (i >= range - range % size)
      i = gen();

    return i % size;
  };
  auto draw = [&](const auto &xs) {
    std::vector<double> v(xs.size());
    for (auto &x : v)
      x = xs[index(xs.size())];

    return median(std::move(v));
  };

  std::vector<double> d;

  for (unsigned i = 0; i < options.rounds; ++i) {
    double x, y;

    if (options.method == bootstrap::paired) {
      std::vector<double> left, right;

      for (std::size_t j = 0; j < a.samples.size(); ++j) {
        auto k = index(a.samples.size());
        left.push_back(a.samples[k]);
        right.push_back(paired_current[k]);
      }

      x = median(std::move(left));
      y = median(std::move(right));
    } else {
      x = draw(a.samples);
      y = draw(b.samples);
    }

    auto value = change(x, y);
    if (!std::isfinite(value)) {
      r.measured = false;
      r.reason = "nonfinite percentage change";

      return "INVALID";
    }

    d.push_back(value);
  }

  std::ranges::sort(d);
  r.low = d[options.rounds / 40 - 1];
  r.high = d[options.rounds - options.rounds / 40 - 1];
  r.has_interval = true;

  if (r.low > options.threshold_pct)
    return a.direction == goal::lower ? "REGRESSED" : "IMPROVED";

  if (r.high < -options.threshold_pct)
    return a.direction == goal::higher ? "REGRESSED" : "IMPROVED";

  return r.low >= -options.threshold_pct && r.high <= options.threshold_pct
             ? "UNCHANGED"
             : "INCONCLUSIVE";
}
} // namespace

report compare(const dataset &base, const dataset &current) {
  return compare(base, current, {});
}

report compare(const dataset &base, const dataset &current,
               const comparison_options &options) {
  std::set<std::string> keys;
  for (auto &[k, v] : base)
    keys.insert(k);

  for (auto &[k, v] : current)
    keys.insert(k);

  report out;

  out.options = options;

  if (options.rounds < 40 || !std::isfinite(options.threshold_pct) ||
      options.threshold_pct < 0) {
    out.exit_code = 2;
    out.error = "invalid comparison options";

    return out;
  }

  if (keys.empty())
    out.exit_code = 2;
  for (auto &k : keys) {
    row r{};

    r.name = k;

    if (base.contains(k))
      r.base = base.at(k);

    if (current.contains(k))
      r.current = current.at(k);

    if ((!base.contains(k) && !current.contains(k))) {
      r.status = "INVALID";
    } else if (!base.contains(k)) {
      r.status = "NEW";
    } else if (!current.contains(k)) {
      r.status = "MISSING";
    } else if (r.base.samples.empty() || r.current.samples.empty()) {
      r.status = (!r.base.unavailable_reason.empty() ||
                  !r.current.unavailable_reason.empty())
                     ? "INCONCLUSIVE"
                     : "INVALID";
      r.reason = "empty samples: " + r.base.unavailable_reason + " " +
                 r.current.unavailable_reason;
    } else {
      r.status = evaluate(r, options);
    }

    if (r.status == "INVALID" || r.status == "INCOMPATIBLE" ||
        r.base.lost_samples.value_or(0) != 0 ||
        r.current.lost_samples.value_or(0) != 0)
      out.exit_code = 2;

    out.rows.push_back(std::move(r));
  }

  std::ranges::stable_sort(out.rows, {}, [](const row &r) {
    return r.status == "REGRESSED" ? -1 - std::abs(r.delta) : 0.;
  });

  return out;
}

report compare(const run &base, const run &current,
               const comparison_options &options) {
  auto valid_base = write_json(base), valid_current = write_json(current);
  if (!valid_base || !valid_current) {
    report invalid;

    invalid.options = options;
    invalid.exit_code = 2;
    invalid.error = !valid_base ? valid_base.error() : valid_current.error();

    return invalid;
  }

  auto normalized = [](const dataset &input) -> std::optional<dataset> {
    dataset result;
    for (const auto &[key, value] : input) {
      if (value.case_id.empty() || value.metric_id.empty() ||
          value.unit.empty() ||
          !result.emplace(stable_key(value), value).second)
        return std::nullopt;
    }

    return result;
  };

  auto a = normalized(base.measurements), b = normalized(current.measurements);
  if (!a || !b) {
    report invalid;

    invalid.options = options;
    invalid.exit_code = 2;
    invalid.error = "empty or duplicate measurement identity";

    return invalid;
  }
  // Match a lone unmatched case/metric pair so geometry differences can be
  // reported explicitly. Ambiguous geometries remain NEW and MISSING.
  for (const auto &[key, value] : *a) {
    if (b->contains(key))
      continue;

    std::size_t base_count = 0, current_count = 0;

    std::string candidate;

    for (const auto &[other_key, other] : *a)
      if (!b->contains(other_key) && other.case_id == value.case_id &&
          other.metric_id == value.metric_id)
        ++base_count;
    for (const auto &[other_key, other] : *b)
      if (!a->contains(other_key) && other.case_id == value.case_id &&
          other.metric_id == value.metric_id) {
        ++current_count;
        candidate = other_key;
      }
    if (base_count == 1 && current_count == 1) {
      auto node = b->extract(candidate);
      node.key() = key;
      b->insert(std::move(node));
    }
  }

  auto out = compare(*a, *b, options);

  out.profiles = current.profiles;
  out.detailed = true;

  for (auto &row : out.rows) {
    if (a->contains(row.name) && b->contains(row.name)) {
      std::set<std::string> ids(row.base.process_ids.begin(),
                                row.base.process_ids.end());
      if (std::ranges::any_of(row.current.process_ids, [&](const auto &id) {
            return ids.contains(id);
          })) {
        row.status = "INVALID";
        row.reason += "process IDs overlap ";
        row.measured = false;
        out.exit_code = 2;
      }
    }
    if (a->contains(row.name) && b->contains(row.name) &&
        (!row.base.lost_samples || !row.current.lost_samples) &&
        row.status != "INVALID" && row.status != "INCOMPATIBLE") {
      row.status = "INCONCLUSIVE";
      row.reason += "unknown data loss ";
      row.measured = false;
      out.exit_code = 2;
    }
  }

  std::set<std::string> fields;
  for (auto key :
       {"toolchain", "stl", "flags", "flow_profile", "backend",
        "backend_version", "cpu", "topology", "smt", "affinity", "governor",
        "kernel", "allocator", "workload_hash", "profiling_mode", "clock"})
    fields.insert(key);

  std::string mismatch;

  for (const auto &key : fields) {
    auto a = base.metadata.find(key), b = current.metadata.find(key);
    if (a == base.metadata.end() || b == current.metadata.end() ||
        !a->second.value || !b->second.value ||
        a->second.value != b->second.value)
      mismatch += key + " ";
  }

  if (base.schema_version != 1 || current.schema_version != 1)
    mismatch += "schema_version ";

  if ((base.metadata.contains("profiling_mode") &&
       base.metadata.at("profiling_mode").value != "none") ||
      (current.metadata.contains("profiling_mode") &&
       current.metadata.at("profiling_mode").value != "none"))
    mismatch += "profiled timing ";

  if (!mismatch.empty()) {
    for (auto &r : out.rows) {
      if (r.status != "NEW" && r.status != "MISSING" && r.status != "INVALID") {
        r.status = "INCOMPATIBLE";
        r.reason += mismatch;
        r.measured = false;
      }
    }

    out.exit_code = 2;
  }

  for (auto &row : out.rows) {
    const auto &s = b->contains(row.name) ? b->at(row.name) : a->at(row.name);
    row.name = std::format(
        "{} · {} · batch {} · {} drivers · {} workers · size {} · seed {}",
        s.case_id, s.metric_id, s.shape.batch, s.shape.driver_threads,
        s.shape.flow_workers, s.shape.workload_size, s.shape.seed);

    if (!s.counter_scope.empty())
      row.name += " · scope " + s.counter_scope;
  }

  return out;
}

namespace {

std::string escape(std::string_view s) {
  std::string v;

  for (char c : s) {
    switch (c) {
    case '<':
      v += "&lt;";

      break;
    case '>':
      v += "&gt;";

      break;
    case '&':
      v += "&amp;";

      break;
    case '|':
      v += "&#124;";

      break;
    case '"':
      v += "&quot;";

      break;
    case '\'':
      v += "&#39;";

      break;
    case '\n':
      v += "&#10;";

      break;
    case '\r':
      v += "&#13;";

      break;
    default:
      v += (static_cast<unsigned char>(c) < 32 || c == 127) ? '?' : c;
    }
  }

  return v;
}

std::string url_path(std::string_view value) {
  constexpr char hex[] = "0123456789ABCDEF";

  std::string out;

  for (unsigned char c : value) {
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
        (c >= '0' && c <= '9') || c == '/' || c == '-' || c == '_' ||
        c == '.') {
      out += static_cast<char>(c);
    } else {
      auto byte = static_cast<unsigned>(c);

      out += '%';
      out += hex[byte >> 4U];
      out += hex[byte & 15U];
    }
  }

  return out;
}

std::string terminal_text(std::string_view value) {
  std::string out;
  for (unsigned char c : value)
    out += c < 32 || c == 127 ? '?' : static_cast<char>(c);

  return out;
}

std::string terminal_fit(std::string_view value, std::size_t width) {
  auto out = terminal_text(value);
  if (out.size() <= width)
    return out;
  if (width < 4)
    return out.substr(0, width);

  auto end = width - 3;
  while (end && (static_cast<unsigned>(static_cast<unsigned char>(out[end])) &
                 0xc0U) == 0x80U)
    --end;

  return out.substr(0, end) + "...";
}

void dump(std::ostream &o, const series &s) {
  if (s.samples.empty()) {
    o << "null";
    return;
  }

  o << "{\"unit\":" << nlohmann::json(s.unit).dump()
    << ",\"environment\":" << nlohmann::json(s.environment).dump()
    << ",\"goal\":\"" << (s.direction == goal::lower ? "lower" : "higher")
    << "\",\"samples\":[";

  bool first = true;
  for (double x : s.samples) {
    if (!first)
      o << ',';

    if (std::isfinite(x))
      o << x;
    else
      o << "null";

    first = false;
  }

  o << "]}";
}
} // namespace

report summarize(const run &input) {
  report result;

  result.view = report_view::run;
  result.detailed = true;
  result.profiles = input.profiles;

  for (const auto &[key, measurement] : input.measurements) {
    const auto &shape = measurement.shape;

    row entry;

    entry.name = std::format(
        "{} · {} ({} workers, {} drivers, batch {}, size {}, seed {})",
        measurement.case_id, measurement.metric_id, shape.flow_workers,
        shape.driver_threads, shape.batch, shape.workload_size, shape.seed);
    entry.current = measurement;
    entry.status = measurement.samples.empty() ? "UNAVAILABLE" : "MEASURED";
    entry.reason = measurement.unavailable_reason;

    result.rows.push_back(std::move(entry));
  }

  return result;
}

std::string render(const report &result, format f) {
  std::ostringstream o;

  const bool summary = result.view == report_view::run;

  if (f == format::json) {
    o << std::setprecision(17) << "{\"schema_version\":1";
    if (summary) {
      o << ",\"view\":\"run\"";
    } else {
      o << ",\"method\":\""
        << (result.options.method == bootstrap::paired ? "paired"
                                                       : "independent")
        << "-bootstrap-median\",\"rounds\":" << result.options.rounds
        << ",\"seed\":" << result.options.seed;
      if (result.options.threshold_pct > 0)
        o << ",\"threshold_pct\":" << result.options.threshold_pct;
    }

    o << ",\"exit_code\":" << result.exit_code << ",\"rows\":[";

    bool first = true;
    for (auto &r : result.rows) {
      if (!first)
        o << ',';

      first = false;

      o << "{\"case\":" << nlohmann::json(r.name).dump()
        << ",\"status\":" << nlohmann::json(r.status).dump();
      if (!summary) {
        o << ",\"baseline\":";
        dump(o, r.base);
      }

      o << ",\"current\":";

      dump(o, r.current);
      if (!summary) {
        o << ",\"delta_pct\":";
        if (r.measured)
          o << r.delta;
        else
          o << "null";

        o << ",\"ci95_pct\":";
        if (r.measured && r.has_interval)
          o << '[' << r.low << ',' << r.high << ']';
        else
          o << "null";
      }

      if (!r.reason.empty())
        o << ",\"reason\":" << nlohmann::json(r.reason).dump();

      o << '}';
    }

    o << ']';
    if (!result.error.empty())
      o << ",\"error\":" << nlohmann::json(result.error).dump();

    if (!result.profiles.empty()) {
      nlohmann::json profiles = nlohmann::json::array();

      for (const auto &p : result.profiles) {
        auto metadata = nlohmann::json::object();
        for (const auto &[name, value] : p.metadata)
          metadata[name] = {
              {"value", value.value ? nlohmann::json(*value.value) : nullptr},
              {"reason", value.reason}};

        profiles.push_back({{"tool", p.tool},
                            {"path", p.path},
                            {"status", p.status},
                            {"reason", p.reason},
                            {"metadata", std::move(metadata)}});
      }

      o << ",\"profiles\":" << profiles.dump();
    }

    return o.str() + "}\n";
  }

  bool html = f == format::html, md = f == format::markdown;

  unsigned terminal_width = 80;

  if (const char *columns = std::getenv("COLUMNS")) {
    auto end = columns + std::char_traits<char>::length(columns);

    unsigned parsed{};

    auto [ptr, error] = std::from_chars(columns, end, parsed);
    if (error == std::errc{} && ptr == end && parsed >= 20)
      terminal_width = parsed;
  }

  if (html)
    o << "<!doctype html><html lang=en><meta charset=utf-8><title>Flow "
         "report</title><style>body{font:16px "
         "system-ui;margin:5%;color:#183247}table{border-collapse:collapse;"
         "width:100%}td,th{padding:12px;text-align:left;border-bottom:1px "
         "solid "
         "#ccd5de;font-variant-numeric:tabular-nums}th{background:#173651;"
         "color:white}.REGRESSED{color:#ab281b}.IMPROVED{color:#006750}</"
         "style><h1>Flow / ";
  else if (md)
    o << "## Flow / ";

  o << (summary ? "MEASUREMENTS" : "COMPARISON");
  if (summary) {
    o << (html ? "</h1><table>" : "\n\n");
  } else {
    o << (html ? "</h1><p>" : "\n")
      << (result.options.method == bootstrap::paired ? "Paired" : "Independent")
      << " medians | 95% bootstrap CI";
    if (result.options.threshold_pct > 0)
      o << " | threshold " << result.options.threshold_pct << "%";

    o << (html ? "</p><table>" : "\n\n");
  }

  if (!result.error.empty())
    o << (html ? escape(result.error) : result.error) << '\n';

  auto line = [&](const std::string &a, const std::string &b,
                  const std::string &c, const std::string &d,
                  const std::string &e, const std::string &g,
                  bool head = false) {
    if (summary) {
      if (html) {
        const auto *tag = head ? "th" : "td";

        o << "<tr>";
        for (const auto &cell : {a, c, g})
          o << std::format("<{}>{}</{}>", tag, escape(cell), tag);

        o << "</tr>\n";
      } else if (md) {
        o << std::format("| {} | {} | {} |\n", escape(a), escape(c), escape(g));
      } else if (!head) {
        o << terminal_fit(a, terminal_width) << '\n';
        o << terminal_fit("  " + c + "  " + g, terminal_width) << '\n';
      }

      return;
    }

    if (html) {
      auto tag = head ? "th" : "td";

      o << "<tr>";
      for (auto &cell : {a, b, c, d, e, g})
        o << std::format("<{} class=\"{}\">{}</{}>", tag,
                         cell == g && !head ? g : "", escape(cell), tag);

      o << "</tr>\n";
    } else if (md)
      o << std::format("| {} | {} | {} | {} | {} | {} |\n", escape(a),
                       escape(b), escape(c), d, e, g);
    else if (result.detailed && terminal_width < 100) {
      if (!head) {
        o << terminal_fit(a, terminal_width) << '\n';
        o << terminal_fit("  " + g, terminal_width) << '\n';
        o << terminal_fit("  baseline " + b + "  current " + c, terminal_width)
          << '\n';
        o << terminal_fit("  delta " + d + "  CI " + e, terminal_width) << '\n';
      }
    } else
      o << std::format("{:<22} {:>12} {:>12} {:>9} {:>20}  {}\n",
                       terminal_text(a), terminal_text(b), terminal_text(c),
                       terminal_text(d), terminal_text(e), terminal_text(g));
  };
  if (summary)
    line("Case", "", "Median", "", "", "Status", true);
  else
    line("Case", "Baseline", "Current", "Delta", "95% CI (%)", "Status", true);
  if (md)
    o << (summary ? "|---|---:|---|\n" : "|---|---:|---:|---:|---:|---|\n");

  auto value = [](auto &s) {
    return s.samples.empty() ||
                   !std::ranges::all_of(
                       s.samples, [](double x) { return std::isfinite(x); })
               ? std::string("-")
               : std::format("{:.5g} {}", median(s.samples), s.unit);
  };
  for (auto &r : result.rows)
    line(r.name, value(r.base), value(r.current),
         r.measured ? std::format("{:+.2f}%", r.delta) : "-",
         r.measured && r.has_interval
             ? std::format("[{:+.2f}, {:+.2f}]", r.low, r.high)
             : "-",
         r.reason.empty() ? r.status : r.status + ": " + r.reason);

  if (html) {
    o << "</table>";
    if (result.detailed) {
      o << "<p>Click a heading to sort. Raw process observations follow.</p>";
      for (const auto &r : result.rows) {
        o << "<details><summary>" << escape(r.name) << "</summary>";
        if (!summary) {
          o << "<p>Baseline: ";
          for (auto v : r.base.samples)
            o << std::setprecision(17) << v << ' ';

          o << "</p>";
        }

        o << (summary ? "<p>Samples: " : "<p>Current: ");
        for (auto v : r.current.samples)
          o << std::setprecision(17) << v << ' ';

        o << "</p>";
        for (const auto &latencies : r.current.latency_observations) {
          o << "<p>Latency observations: ";
          for (auto value : latencies)
            o << std::setprecision(17) << value << ' ';

          o << "</p>";
        }

        for (const auto &histogram : r.current.histograms) {
          o << "<p>Histogram (upper bound: count): ";
          for (std::size_t i = 0; i < histogram.counts.size(); ++i)
            o << std::setprecision(17) << histogram.upper_bounds[i] << ": "
              << histogram.counts[i] << ' ';

          o << "</p><svg role=\"img\" aria-label=\"Histogram counts\" "
               "viewBox=\"0 0 400 100\">";

          if (!histogram.counts.empty()) {
            auto max = *std::ranges::max_element(histogram.counts);
            for (std::size_t i = 0; i < histogram.counts.size(); ++i) {
              double height =
                  max ? 90. * static_cast<double>(histogram.counts[i]) /
                            static_cast<double>(max)
                      : 0.;
              double width =
                  400. / static_cast<double>(histogram.counts.size());
              o << std::format("<rect x=\"{}\" y=\"{}\" width=\"{}\" "
                               "height=\"{}\" fill=\"#173651\"/>",
                               static_cast<double>(i) * width, 100. - height,
                               width, height);
            }
          }

          o << "</svg>";
        }

        o << "</details>";
      }

      o << "<script>document.querySelectorAll('th').forEach((h,i)=>h.onclick=()"
           "=>{"
           "let t=h.closest('table'),a=Array.from(t.rows).slice(1);"
           "a.sort((x,y)=>x.cells[i].textContent.localeCompare("
           "y.cells[i].textContent,undefined,{numeric:true}));"
           "a.forEach(r=>t.appendChild(r))})</script>";
    }
  }
  if (!result.profiles.empty()) {
    o << (html ? "<h2>Profiles</h2><ul>" : "\nProfiles:\n");
    for (const auto &p : result.profiles) {
      if (html) {
        o << "<li>" << escape(p.tool) << ": ";
        if (!p.path.empty())
          o << "<a href=\"" << url_path(p.path) << "\">" << escape(p.path)
            << "</a> ";

        o << escape(p.status) << " " << escape(p.reason);
        if (!p.metadata.empty()) {
          o << "<dl>";
          for (const auto &[name, value] : p.metadata)
            o << "<dt>" << escape(name) << "</dt><dd>"
              << escape(value.value.value_or(value.reason)) << "</dd>";

          o << "</dl>";
        }

        o << "</li>";
      } else {
        auto value = p.tool + ": " + p.status + " " + p.path + " " + p.reason;
        o << (md ? escape(value) : terminal_fit(value, terminal_width)) << '\n';
      }
    }

    if (html)
      o << "</ul>";
  }

  if (html)
    o << "</html>\n";

  return o.str();
}
} // namespace flow::bench
