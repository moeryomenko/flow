#pragma once

#include <flow/cpu/primitives.hpp>
#include <flow/hosted.hpp>
#include <flow/memory.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <type_traits>
#include <utility>

namespace flow::cpu {

enum class kernel_kind : std::uint8_t {
  affine_f32,
  probe_u32,
  positive_square_sum_i32,
  probe_refill_u32,
};
enum class vector_isa : std::uint8_t { avx2, avx2_fma, avx512f };
// Setup-only snapshot. A pool always certifies its workers again.
enum class vector_status : std::uint8_t {
  ready,
  backend_unavailable,
  affinity_unavailable,
  topology_unavailable,
  insufficient_cores,
  bind_failed,
  mask_mismatch,
  unsupported_isa,
  invalid_request,
  invalid_topology
};

struct vector_qualification {
  vector_status status{vector_status::invalid_request};
  std::size_t allowed{};
  std::size_t cores{};
  std::size_t verified{};
};

[[nodiscard]] auto qualify_vector_pool(std::size_t workers, vector_isa isa)
    -> vector_qualification;

enum class numerical_mode : std::uint8_t { split, fused };
enum class store_mode : std::uint8_t { temporal, streaming };
enum class kernel_error : std::uint8_t { invalid_manifest, unsupported };
enum class dispatch_error : std::uint8_t {
  wrong_pool,
  invalid_bindings,
  queue_full,
  busy,
};

// Built-in version 1 variants. Only the fixed probe supports prefetch.
struct kernel_manifest {
  kernel_kind kind{kernel_kind::affine_f32};
  vector_isa isa{vector_isa::avx2};
  numerical_mode numerical{numerical_mode::split};
  store_mode stores{store_mode::temporal};
  std::uint8_t probe_hops{};
  std::uint8_t probe_rounds_per_segment{};
  bool prefetch_next{};
};

// These leases designate exact, already published slices (see docs/api/cpu.md).
struct kernel_bindings {
  memory::const_buffer_lease input;
  memory::buffer_lease output;
  memory::const_buffer_lease starts{};
};

struct dispatch_options {
  float scale{1.0F};
  float bias{};
};

// Setup returns a pool-bound, immutable certificate. It borrows the pool.
class kernel_handle {
  friend struct detail::kernel_access;
  kernel_handle(vector_scheduler scheduler, kernel_manifest manifest) noexcept
      : scheduler_(std::move(scheduler)), manifest_(manifest) {}

  vector_scheduler scheduler_;
  kernel_manifest manifest_;
};

[[nodiscard]] auto register_kernel(vector_scheduler scheduler,
                                   kernel_manifest manifest) noexcept
    -> std::expected<kernel_handle, kernel_error>;

namespace detail {
enum class kernel_publication : std::uint8_t {
  accepted,
  closed,
  wrong_pool,
  invalid_bindings,
  queue_full,
  busy,
};

struct kernel_work {
  kernel_handle handle;
  kernel_bindings bindings;
  dispatch_options options;
  bool (*stop_requested)(kernel_work const &) noexcept;
  void (*complete)(kernel_work &, bool) noexcept;
  std::size_t cursor{};
  std::span<std::byte> output{};
  struct probe_state {
    std::array<std::uint32_t, 8> next{};
    std::size_t chains{};
    std::uint8_t remaining{};
  } probe{};
  std::uint64_t partial{};
  simd::batch<8, simd::mode::refill> refill{0};
  std::array<std::uint8_t, 8> left{};
};

[[nodiscard]] auto publish_kernel(vector_scheduler const &scheduler,
                                  kernel_work &work) noexcept
    -> kernel_publication;
[[nodiscard]] auto publish_kernel_with_inplace_stop(vector_scheduler const &,
                                                    kernel_work &) noexcept
    -> kernel_publication;

class kernel_sender {
  using signatures = native_detail::completion_signatures<
      native_detail::set_value_t(), native_detail::set_stopped_t(),
      native_detail::set_error_t(dispatch_error)>;

  template <class Receiver> class operation : private kernel_work {
    using token_type =
        stop_token_of_t<native_detail::env_of_t<Receiver const &>>;
    static constexpr bool inplace =
        std::same_as<token_type, inplace_stop_token>;

  public:
    using operation_state_concept = native_detail::operation_state_t;

    template <class R>
    operation(kernel_sender const &sender, R &&receiver) noexcept
        : kernel_work{sender.handle_, sender.bindings_, sender.options_,
                      unstoppable_token<token_type> ? nullptr : &stopping,
                      &deliver},
          scheduler_(sender.scheduler_), receiver_(std::forward<R>(receiver)) {}
    operation(operation &&) = delete;

    void start() & noexcept {
      if constexpr (inplace)
        stop_ =
            get_stop_token(native_detail::get_env(std::as_const(receiver_)));
      if (stop_requested && stopping(*this)) {
        deliver(*this, true);
        return;
      }
      switch (inplace ? publish_kernel_with_inplace_stop(scheduler_, *this)
                      : publish_kernel(scheduler_, *this)) {
      case kernel_publication::accepted:
        return;
      case kernel_publication::closed:
        deliver(*this, true);

        return;
      case kernel_publication::wrong_pool:
        fail(dispatch_error::wrong_pool);

        return;
      case kernel_publication::invalid_bindings:
        fail(dispatch_error::invalid_bindings);

        return;
      case kernel_publication::queue_full:
        fail(dispatch_error::queue_full);

        return;
      case kernel_publication::busy:
        fail(dispatch_error::busy);

        return;
      }
    }

  private:
    static bool stopping(kernel_work const &work) noexcept {
      auto const &self = static_cast<operation const &>(work);
      if constexpr (inplace)
        return self.stop_.stop_requested();
      else
        return native_detail::detail::schedule_stop_requested(self.receiver_);
    }

    static void deliver(kernel_work &work, bool stopped) noexcept {
      auto &self = static_cast<operation &>(work);
      self.bindings = {};
      if (stopped)
        native_detail::set_stopped(std::move(self.receiver_));
      else
        native_detail::set_value(std::move(self.receiver_));
    }

    void fail(dispatch_error error) noexcept {
      this->bindings = {};
      native_detail::set_error(std::move(receiver_), std::move(error));
    }

    vector_scheduler scheduler_;
    Receiver receiver_;
    [[no_unique_address]]
    std::conditional_t<inplace, inplace_stop_token, never_stop_token> stop_{};
  };

private:
  friend struct native_detail::detail::resource_access;
  template <class>
  friend struct native_detail::detail::connect_transformed_sender;
  using resource_contract = native_detail::detail::resource_contract<
      native_detail::detail::resource_kind::reusable, signatures>;

public:
  kernel_sender(vector_scheduler scheduler, kernel_handle handle,
                kernel_bindings bindings, dispatch_options options) noexcept
      : scheduler_(std::move(scheduler)), handle_(std::move(handle)),
        bindings_(std::move(bindings)), options_(options) {}

private:
  auto resource_attributes() const noexcept {
    return native_detail::detail::schedule_attributes<vector_scheduler, false>{
        scheduler_};
  }

  template <native_detail::receiver_of<signatures> R>
    requires std::is_nothrow_constructible_v<std::remove_cvref_t<R>, R>
  auto connect(R &&receiver) const noexcept {
    return operation<std::remove_cvref_t<R>>(*this, std::forward<R>(receiver));
  }

  vector_scheduler scheduler_;
  kernel_handle handle_;
  kernel_bindings bindings_;
  dispatch_options options_;
};
} // namespace detail

// Lazy sender. Connect copies leases into the operation's fixed state.
[[nodiscard]] inline auto dispatch(vector_scheduler scheduler,
                                   kernel_handle handle,
                                   kernel_bindings bindings,
                                   dispatch_options options = {}) noexcept {
  return detail::kernel_sender(std::move(scheduler), std::move(handle),
                               std::move(bindings), options);
}

} // namespace flow::cpu
