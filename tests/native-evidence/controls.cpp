#include "verify.hpp"

#include <boost/ut.hpp>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

namespace fs = std::filesystem;
using boost::ut::expect;
using boost::ut::operator""_test;

void write(const fs::path &path, const std::string &data) {
  fs::create_directories(path.parent_path());

  std::ofstream(path) << data;
}

bool contains(const nlohmann::ordered_json &verdict,
              const std::string &problem) {
  for (const auto &entry : verdict.at("problems"))
    if (entry == problem)
      return true;
  return false;
}

std::string read(const fs::path &path) {
  std::ifstream input(path);

  return {std::istreambuf_iterator<char>(input), {}};
}

int process_controls(const fs::path &root) {
  const auto verdict = [&](const char *name) {
    return nlohmann::ordered_json::parse(
        read(root / name / "evidence/verdict.json"));
  };
  const auto check = [&](const char *name, const char *runner_exit,
                         const char *ctest_exit, const char *problem) {
    expect(read(root / name / "runner.exit") == runner_exit);
    expect(read(root / name / "evidence/ctest.exit") == ctest_exit);

    const auto value = verdict(name);

    if (*problem)
      expect(contains(value, problem));
    else
      expect(value.at("problems").empty());
  };

  "process/complete"_test = [&] {
    check("complete", "0\n", "0\n", "");
    const auto cases = verdict("complete").at("cases");

    expect(cases.at("mandatory").at("status") == "passed");
    expect(cases.at("other").at("status") == "passed");
  };

  "process/missing registration"_test = [&] {
    check("missing", "1\n", "0\n", "missing registration: mandatory");
  };

  "process/empty selection"_test = [&] {
    expect(read(root / "empty/runner.exit") == "1\n");
    expect(read(root / "empty/evidence/ctest.exit") != "0\n");
    expect(contains(verdict("empty"), "empty CTest selection"));
  };

  "process/required skip"_test = [&] {
    check("required-skip", "1\n", "0\n", "unexpected skip: mandatory");
  };

  "process/allowed skip"_test = [&] {
    check("allowed-skip", "0\n", "0\n", "");
    const auto entry = verdict("allowed-skip").at("cases").at("mandatory");

    expect(entry.at("status") == "skipped");
    expect(entry.at("reason") ==
           "Optional facility outside the selected profile");
  };

  "process/missing child"_test = [&] {
    check("missing-child", "1\n", "0\n", "missing child report: nested");
  };

  "process/child build failure"_test = [&] {
    check("child-build", "1\n", "0\n",
          "missing or unsuccessful child build: nested");
    const auto child = root / "child-build/evidence/children/nested-test";
    expect(read(child / "build.exit") != "0\n");
    expect(fs::exists(child / "registered.log"));
    expect(read(child / "required-tests.txt") == "child-case\n");

    const auto xml = read(child / "ctest-not-run.xml");

    expect(xml.find("name=\"child-case\" status=\"notrun\"") !=
           std::string::npos);
    expect(xml.find("build failed") != std::string::npos);
    expect(!fs::exists(child / "ctest/results.xml"));
  };

  return boost::ut::cfg<boost::ut::override>.run();
}

int main(int argc, char **argv) {
  if (argc == 3 && std::string(argv[2]) == "process")
    return process_controls(argv[1]);
  if (argc != 2)
    return 2;
  const fs::path root = argv[1];
  const auto fixture = [&](const std::string &name, const std::string &xml) {
    auto dir = root / name;
    write(dir / "expected.json",
          R"({"required":["mandatory"],"allowed_skips":{},"children":[]})");
    write(dir / "registered.log",
          R"({"tests":[{"name":"mandatory","command":[]}]})");
    write(dir / "registered.exit", "0\n");
    write(dir / "ctest.exit", "0\n");
    write(dir / "results.xml", xml);

    return dir;
  };

  "complete case passes"_test = [&] {
    auto dir = fixture(
        "complete",
        R"(<testsuite><testcase name="mandatory" status="run"/></testsuite>)");
    expect(flow::test_evidence::verify(dir).at("problems").empty());
  };

  "empty report fails despite successful exit"_test = [&] {
    auto dir = fixture("empty-report", R"(<testsuite/>)");
    write(dir / "registered.log", R"({"tests":[]})");
    expect(contains(flow::test_evidence::verify(dir), "empty CTest selection"));
  };

  "duplicate result fails"_test = [&] {
    auto dir = fixture(
        "duplicate",
        R"(<testsuite><testcase name="mandatory" status="run"/><testcase name="mandatory" status="run"/></testsuite>)");
    expect(contains(flow::test_evidence::verify(dir),
                    "duplicate result: mandatory"));
  };

  "required skip fails"_test = [&] {
    auto dir = fixture(
        "skipped",
        R"(<testsuite><testcase name="mandatory" status="notrun"><skipped/></testcase></testsuite>)");
    expect(contains(flow::test_evidence::verify(dir),
                    "unexpected skip: mandatory"));
  };

  "missing child fails"_test = [&] {
    auto dir = fixture(
        "child",
        R"(<testsuite><testcase name="mandatory" status="run"/></testsuite>)");
    write(
        dir / "registered.log",
        R"({"tests":[{"name":"mandatory","command":["-Devidence_suite=nested"]}]})");
    expect(contains(flow::test_evidence::verify(dir),
                    "missing child report: nested"));
  };

  "malformed JUnit fails"_test = [&] {
    auto dir = fixture("malformed", "<testsuite>");

    expect(contains(flow::test_evidence::verify(dir), "empty CTest selection"));
  };

  "missing registration fails"_test = [&] {
    auto dir = fixture(
        "missing-registration",
        R"(<testsuite><testcase name="other" status="run"/></testsuite>)");
    write(dir / "registered.log",
          R"({"tests":[{"name":"other","command":[]}]})");
    expect(contains(flow::test_evidence::verify(dir),
                    "missing registration: mandatory"));
  };

  "duplicate registration fails"_test = [&] {
    auto dir = fixture(
        "duplicate-registration",
        R"(<testsuite><testcase name="mandatory" status="run"/></testsuite>)");
    write(dir / "registered.log",
          R"({"tests":[{"name":"mandatory"},{"name":"mandatory"}]})");
    expect(contains(flow::test_evidence::verify(dir),
                    "duplicate test registration"));
  };

  "unregistered result fails"_test = [&] {
    auto dir = fixture(
        "unregistered",
        R"(<testsuite><testcase name="other" status="run"/></testsuite>)");
    expect(contains(flow::test_evidence::verify(dir),
                    "unregistered test result: other"));
    expect(contains(flow::test_evidence::verify(dir),
                    "missing test result: mandatory"));
  };

  "allowed skip passes"_test = [&] {
    auto dir = fixture(
        "allowed",
        R"(<testsuite><testcase name="mandatory" status="notrun"><skipped/></testcase></testsuite>)");
    write(
        dir / "expected.json",
        R"({"required":[],"allowed_skips":{"mandatory":"optional"},"children":[]})");
    expect(flow::test_evidence::verify(dir).at("problems").empty());
  };

  "child build failure is propagated"_test = [&] {
    auto dir = fixture(
        "child-build",
        R"(<testsuite><testcase name="mandatory" status="run"/></testsuite>)");
    write(
        dir / "expected.json",
        R"({"required":["mandatory"],"allowed_skips":{},"children":["nested"]})");
    write(dir / "children/child/suite.txt", "nested\n");
    write(dir / "children/child/configure.exit", "0\n");
    write(dir / "children/child/build.exit", "1\n");
    const auto verdict = flow::test_evidence::verify(dir);

    expect(contains(verdict, "missing or unsuccessful child build: nested"));
    expect(contains(verdict, "missing child CTest evidence: nested"));
  };

  "child verdict is propagated"_test = [&] {
    auto dir = fixture(
        "child-verdict",
        R"(<testsuite><testcase name="mandatory" status="run"/></testsuite>)");
    write(
        dir / "expected.json",
        R"({"required":["mandatory"],"allowed_skips":{},"children":["nested"]})");
    write(dir / "children/child/suite.txt", "nested\n");
    write(dir / "children/child/configure.exit", "0\n");
    write(dir / "children/child/build.exit", "0\n");
    const auto child = dir / "children/child/ctest";
    write(child / "expected.json",
          R"({"required":["child-case"],"allowed_skips":{},"children":[]})");
    write(child / "registered.log", R"({"tests":[]})");
    write(child / "results.xml", R"(<testsuite/>)");
    write(child / "registered.exit", "0\n");
    write(child / "ctest.exit", "0\n");
    expect(contains(flow::test_evidence::verify(dir),
                    "nested: missing registration: child-case"));
  };

  return boost::ut::cfg<boost::ut::override>.run();
}
