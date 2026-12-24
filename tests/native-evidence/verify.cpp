#include "verify.hpp"

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#include <pugixml.hpp>

namespace flow::test_evidence {
namespace {

using json = nlohmann::ordered_json;
namespace fs = std::filesystem;

std::string read(const fs::path &path) {
  constexpr std::uintmax_t max_report_bytes = 64U * 1024U * 1024U;
  if (fs::file_size(path) > max_report_bytes) {
    throw std::runtime_error("report exceeds 64 MiB: " + path.string());
  }

  std::ifstream input(path, std::ios::binary);
  if (!input) {
    throw std::runtime_error("cannot read " + path.string());
  }

  return {std::istreambuf_iterator<char>(input), {}};
}

std::string strip(std::string text) {
  constexpr auto whitespace = " \t\r\n";

  const auto first = text.find_first_not_of(whitespace);
  if (first == std::string::npos)
    return {};

  return text.substr(first, text.find_last_not_of(whitespace) - first + 1);
}

bool successful(const fs::path &path) {
  try {
    return strip(read(path)) == "0";
  } catch (const std::exception &) {
    return false;
  }
}

void collect_cases(pugi::xml_node node, std::vector<pugi::xml_node> &cases) {
  for (auto child : node.children()) {
    if (std::string_view(child.name()) == "testcase")
      cases.push_back(child);

    collect_cases(child, cases);
  }
}
} // namespace

json verify_impl(const fs::path &output, unsigned depth) {
  if (depth > 32)
    throw std::runtime_error("child evidence exceeds nesting limit");

  auto problems = json::array();

  auto cases = json::object();

  const auto expected = json::parse(read(output / "expected.json"));
  const auto required = expected.at("required").get<std::set<std::string>>();
  const auto allowed =
      expected.at("allowed_skips").get<std::map<std::string, std::string>>();
  auto children = expected.at("children").get<std::set<std::string>>();

  std::set<std::string> registered;

  try {
    const auto registrations =
        json::parse(read(output / "registered.log")).at("tests");
    if (!registrations.is_array())
      throw std::runtime_error("tests is not an array");
    for (const auto &registration : registrations) {
      const auto name = registration.at("name").get<std::string>();
      if (!registered.insert(name).second)
        problems.push_back("duplicate test registration");

      for (const auto &arg : registration.value("command", json::array())) {
        const auto text = arg.get<std::string>();

        constexpr std::string_view prefix = "-Devidence_suite=";
        if (text.starts_with(prefix))
          children.insert(text.substr(prefix.size()));
      }
    }
  } catch (const std::exception &e) {
    problems.push_back(std::string("missing or invalid registration report: ") +
                       e.what());

    registered.clear();
  }

  pugi::xml_document doc;

  std::vector<pugi::xml_node> results;

  try {
    const auto xml = read(output / "results.xml");

    const auto parsed = doc.load_buffer(xml.data(), xml.size());
    if (!parsed)
      throw std::runtime_error(parsed.description());

    collect_cases(doc, results);
  } catch (const std::exception &e) {
    problems.push_back(std::string("missing or invalid CTest JUnit: ") +
                       e.what());
  }

  for (const auto result : results) {
    const auto name_attr = result.attribute("name");
    if (!name_attr || std::string_view(name_attr.value()).empty()) {
      problems.push_back("invalid testcase: missing name");
      continue;
    }

    const std::string name = name_attr.value();
    if (cases.contains(name))
      problems.push_back("duplicate result: " + name);
    if (result.child("skipped")) {
      const auto reason = allowed.find(name);
      if (reason == allowed.end() || reason->second.empty() ||
          required.contains(name))
        problems.push_back("unexpected skip: " + name);

      cases[name] = {{"status", "skipped"},
                     {"reason", reason == allowed.end()
                                    ? json(nullptr)
                                    : json(reason->second)}};
    } else if (std::string_view(result.attribute("status").value()) != "run" ||
               result.child("failure") || result.child("error")) {
      cases[name] = {{"status", "failed"}};
      problems.push_back("test failed: " + name);
    } else
      cases[name] = {{"status", "passed"}};
  }

  if (registered.empty() || cases.empty())
    problems.push_back("empty CTest selection");

  auto expected_cases = required;
  for (const auto &[name, reason] : allowed)
    expected_cases.insert(name);

  for (const auto &name : expected_cases)
    if (!registered.contains(name))
      problems.push_back("missing registration: " + name);

  for (const auto &name : registered)
    if (!cases.contains(name))
      problems.push_back("missing test result: " + name);
  for (const auto &[name, value] : cases.items())
    if (!registered.contains(name))
      problems.push_back("unregistered test result: " + name);

  for (const auto *phase : {"registered", "ctest"})
    if (!successful(output / (std::string(phase) + ".exit")))
      problems.push_back(std::string("missing or unsuccessful ") + phase +
                         " exit status");

  std::set<std::string> reports;

  const auto child_dir = output / "children";
  if (fs::exists(child_dir)) {
    for (const auto &entry : fs::directory_iterator(child_dir)) {
      const auto marker = entry.path() / "suite.txt";
      if (!fs::is_regular_file(marker))
        continue;

      const auto name = strip(read(marker));
      if (!reports.insert(name).second)
        problems.push_back("duplicate child report: " + name);

      for (const auto *phase : {"configure", "build"})
        if (!successful(entry.path() / (std::string(phase) + ".exit")))
          problems.push_back(std::string("missing or unsuccessful child ") +
                             phase + ": " + name);

      const auto child = entry.path() / "ctest";
      if (!fs::is_regular_file(child / "expected.json"))
        problems.push_back("missing child CTest evidence: " + name);
      else {
        try {
          for (const auto &problem :
               verify_impl(child, depth + 1).at("problems"))
            problems.push_back(name + ": " + problem.get<std::string>());
        } catch (const std::exception &e) {
          problems.push_back(name +
                             ": invalid child CTest evidence: " + e.what());
        }
      }
    }
  }

  for (const auto &name : children)
    if (!reports.contains(name))
      problems.push_back("missing child report: " + name);

  return {{"problems", problems}, {"cases", cases}};
}

json verify(const fs::path &output) { return verify_impl(output, 0); }
} // namespace flow::test_evidence
