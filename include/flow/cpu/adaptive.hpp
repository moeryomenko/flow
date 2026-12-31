#pragma once

#include <flow/cpu.hpp>
#include <flow/cpu/probe-selector.hpp>

#include <cstdint>
#include <expected>
#include <utility>

namespace flow::cpu {

// An immutable pair of certificates for the same pool, table semantics and
// segment shape. Selecting one never submits work or changes an active plan.
class probe_pair {
public:
  [[nodiscard]] kernel_handle select(probe_mode choice) const noexcept {
    return choice == probe_mode::refill ? refill_ : fixed_;
  }

private:
  friend auto register_probe_pair(vector_scheduler, unsigned, unsigned) noexcept
      -> std::expected<probe_pair, kernel_error>;

  probe_pair(kernel_handle fixed, kernel_handle refill) noexcept
      : fixed_(std::move(fixed)), refill_(std::move(refill)) {}

  kernel_handle fixed_;
  kernel_handle refill_;
};

[[nodiscard]] inline auto register_probe_pair(vector_scheduler scheduler,
                                              unsigned hops,
                                              unsigned rounds) noexcept
    -> std::expected<probe_pair, kernel_error> {
  if (!hops || hops > 64 || !rounds || rounds > 8 || rounds > hops)
    return std::unexpected(kernel_error::invalid_manifest);

  kernel_manifest shape{.kind = kernel_kind::probe_u32,
                        .probe_hops = static_cast<std::uint8_t>(hops),
                        .probe_rounds_per_segment =
                            static_cast<std::uint8_t>(rounds)};

  auto fixed = register_kernel(scheduler, shape);
  if (!fixed)
    return std::unexpected(fixed.error());

  shape.kind = kernel_kind::probe_refill_u32;

  auto refill = register_kernel(std::move(scheduler), shape);
  if (!refill)
    return std::unexpected(refill.error());

  return probe_pair{std::move(*fixed), std::move(*refill)};
}

} // namespace flow::cpu
