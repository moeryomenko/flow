#include "platform.hpp"

#include <algorithm>
#include <charconv>
#include <expected>
#include <string>
#include <thread>

#if FLOW_NATIVE_VECTOR
#include <cpuid.h>
#include <sched.h>

#include <fstream>
#endif

namespace flow::cpu::kernels {
namespace {
constexpr std::uint32_t avx_state = (1U << 26U) | (1U << 27U) | (1U << 28U);
} // namespace

auto decode(std::uint32_t basic, std::uint32_t extended,
            std::uint64_t state) noexcept -> capabilities {
  constexpr std::uint64_t xmm_ymm = 0x06;

  constexpr std::uint64_t opmask_zmm = 0xe0;

  if ((basic & avx_state) != avx_state || (state & xmm_ymm) != xmm_ymm)
    return {};

  return {(extended & (1U << 5U)) != 0, (basic & (1U << 12U)) != 0,
          (extended & (1U << 16U)) != 0 && (state & opmask_zmm) == opmask_zmm};
}

bool supported(capabilities domain, vector_isa isa) noexcept {
  switch (isa) {
  case vector_isa::avx2:
    return domain.avx2;
  case vector_isa::avx2_fma:
    return domain.avx2 && domain.fma;
  case vector_isa::avx512f:
    // Clang's AVX-512F target also enables FMA at the code generation boundary.
    return domain.avx2 && domain.fma && domain.avx512f;
  }

  return false;
}

auto intersect(capabilities left, capabilities right) noexcept -> capabilities {
  return {left.avx2 && right.avx2, left.fma && right.fma,
          left.avx512f && right.avx512f};
}

namespace {
using group = std::vector<std::pair<int, int>>;

// Linux cpulists are ordered, non-overlapping ranges. Compare membership,
// not spelling. Reject inconsistent reports even when both contain self.
auto parse_group(std::string_view text, int cpu) -> group {
  group result;

  bool self = false;

  while (!text.empty()) {
    int first{}, last{};

    const auto end = text.data() + text.size();

    auto [next, error] = std::from_chars(text.data(), end, first);
    if (error != std::errc{} || first < 0 ||
        (!result.empty() && first <= result.back().second))
      return {};

    last = first;
    if (next != end && *next == '-') {
      auto range = std::from_chars(next + 1, end, last);
      if (range.ec != std::errc{} || last < first)
        return {};

      next = range.ptr;
    }

    self |= first <= cpu && cpu <= last;
    if (!result.empty() && first - 1 == result.back().second)
      result.back().second = last;
    else
      result.emplace_back(first, last);

    if (next == end)
      break;
    if (*next != ',')
      return {};

    ++next;
    if (next == end)
      return {};

    text = std::string_view(next, end);
  }

  return self ? result : group{};
}
} // namespace

auto select_cores(std::span<const int> allowed, std::size_t count,
                  std::vector<int> &selected, topology_reader read,
                  void *context) -> vector_qualification {
  using enum vector_status;

  selected.clear();

  if (!count)
    return {invalid_request};

  if (allowed.empty())
    return {affinity_unavailable};

  std::vector<group> groups;

  for (int cpu : allowed) {
    auto line = read(cpu, context);
    if (!line)
      return {topology_unavailable, allowed.size(), selected.size()};

    auto current = parse_group(*line, cpu);
    if (current.empty())
      return {invalid_topology, allowed.size(), selected.size()};
    if (std::ranges::find(groups, current) != groups.end())
      continue;
    for (const auto &prior : groups)
      for (auto [a, b] : prior)
        for (auto [x, y] : current)
          if (a <= y && x <= b)
            return {invalid_topology, allowed.size(), selected.size()};

    groups.push_back(std::move(current));

    selected.push_back(cpu);

    if (selected.size() == count)
      return {ready, allowed.size(), count};
  }

  return {insufficient_cores, allowed.size(), selected.size()};
}

namespace {
auto discover(std::size_t count, std::vector<int> &selected)
    -> vector_qualification {
#if FLOW_NATIVE_VECTOR
  cpu_set_t allowed{};
  if (sched_getaffinity(0, sizeof(allowed), &allowed) != 0)
    return {vector_status::affinity_unavailable};

  std::vector<int> candidates;
  for (int cpu = 0; cpu < CPU_SETSIZE; ++cpu)
    if (CPU_ISSET(cpu, &allowed))
      candidates.push_back(cpu);
  std::string line;

  return select_cores(
      candidates, count, selected,
      [](int cpu, void *context) -> std::optional<std::string_view> {
        std::ifstream topology("/sys/devices/system/cpu/cpu" +
                               std::to_string(cpu) +
                               "/topology/thread_siblings_list");

        auto &text = *static_cast<std::string *>(context);

        if (!topology)
          return std::nullopt;
        if (!std::getline(topology, text) ||
            topology.peek() != std::char_traits<char>::eof() || topology.bad())
          return std::string_view{};

        return text;
      },
      &line);
#else
  static_cast<void>(count);
  static_cast<void>(selected);
  return {vector_status::backend_unavailable};
#endif
}

using inspection = std::expected<capabilities, vector_status>;
auto bind_cpu(int cpu) noexcept -> inspection {
#if FLOW_NATIVE_VECTOR
  if (cpu < 0 || cpu >= CPU_SETSIZE)
    return std::unexpected(vector_status::bind_failed);
  cpu_set_t requested{};
  CPU_SET(cpu, &requested);
  if (sched_setaffinity(0, sizeof(requested), &requested) != 0)
    return std::unexpected(vector_status::bind_failed);

  if (auto actual = inspect_pinned_worker(cpu))
    return *actual;

  return std::unexpected(vector_status::mask_mismatch);
#else
  static_cast<void>(cpu);
  return std::unexpected(vector_status::backend_unavailable);
#endif
}
} // namespace

auto distinct_cpus(std::size_t count) -> std::vector<int> {
  std::vector<int> selected;
  if (discover(count, selected).status != vector_status::ready)
    selected.clear();

  return selected;
}

auto pin_worker(int cpu) noexcept -> std::optional<capabilities> {
  if (auto result = bind_cpu(cpu))
    return *result;

  return std::nullopt;
}

auto inspect_pinned_worker(int cpu) noexcept -> std::optional<capabilities> {
#if FLOW_NATIVE_VECTOR
  if (cpu < 0 || cpu >= CPU_SETSIZE)
    return std::nullopt;
  cpu_set_t effective{};
  if (sched_getaffinity(0, sizeof(effective), &effective) != 0 ||
      CPU_COUNT(&effective) != 1 || !CPU_ISSET(cpu, &effective))
    return std::nullopt;
  unsigned int eax{}, ebx{}, ecx{}, edx{};
  if (__get_cpuid(1, &eax, &ebx, &ecx, &edx) == 0)
    return capabilities{};

  auto const basic = ecx;
  if ((basic & avx_state) != avx_state)
    return capabilities{};
  __asm__ volatile("xgetbv" : "=a"(eax), "=d"(edx) : "c"(0));
  auto const state = (std::uint64_t{edx} << 32U) | eax;
  auto const extended =
      __get_cpuid_count(7, 0, &eax, &ebx, &ecx, &edx) != 0 ? ebx : 0U;

  return decode(basic, extended, state);
#else
  static_cast<void>(cpu);
  return std::nullopt;
#endif
}

} // namespace flow::cpu::kernels

namespace flow::cpu {
auto qualify_vector_pool(std::size_t workers, vector_isa isa)
    -> vector_qualification {
  if (!workers || isa > vector_isa::avx512f)
    return {vector_status::invalid_request};

  std::vector<int> cpus;

  auto result = kernels::discover(workers, cpus);
  if (result.status == vector_status::ready) {
    // All affinity changes are confined to this short-lived thread.
    std::jthread probe([&] {
      result = kernels::check_workers(result, cpus, isa, kernels::bind_cpu);
    });
  }

  return result;
}
} // namespace flow::cpu
