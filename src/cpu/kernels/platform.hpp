#pragma once

#include <flow/cpu.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace flow::cpu::kernels {

struct capabilities {
  bool avx2;
  bool fma;
  bool avx512f;
};

// CPUID leaf 1 ECX, leaf 7 subleaf 0 EBX, and XCR0. An absent leaf is zero.
[[nodiscard]] auto decode(std::uint32_t basic, std::uint32_t extended,
                          std::uint64_t state) noexcept -> capabilities;
[[nodiscard]] bool supported(capabilities domain, vector_isa isa) noexcept;
[[nodiscard]] auto intersect(capabilities left, capabilities right) noexcept
    -> capabilities;

// The injected readers also exercise the production selection policy in tests.
using topology_reader = std::optional<std::string_view> (*)(int, void *);
auto select_cores(std::span<const int> allowed, std::size_t count,
                  std::vector<int> &selected, topology_reader read,
                  void *context) -> vector_qualification;

template <class Pin>
auto check_workers(vector_qualification result, std::span<const int> selected,
                   vector_isa isa, Pin pin) -> vector_qualification {
  if (result.status != vector_status::ready)
    return result;

  for (int cpu : selected) {
    auto worker = pin(cpu);
    if (!worker || !supported(*worker, isa)) {
      result.status = worker ? vector_status::unsupported_isa : worker.error();
      break;
    }

    ++result.verified;
  }

  return result;
}

// Setup-only topology lookup. An empty result means unavailable.
[[nodiscard]] auto distinct_cpus(std::size_t count) -> std::vector<int>;
[[nodiscard]] auto pin_worker(int cpu) noexcept -> std::optional<capabilities>;
[[nodiscard]] auto inspect_pinned_worker(int cpu) noexcept
    -> std::optional<capabilities>;

} // namespace flow::cpu::kernels
