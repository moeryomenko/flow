#pragma once

#include <filesystem>
#include <nlohmann/json.hpp>

namespace flow::test_evidence {

// Inspect the saved CTest registration, JUnit, and nested reports.
nlohmann::ordered_json verify(const std::filesystem::path &output);

} // namespace flow::test_evidence
