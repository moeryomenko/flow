#pragma once

#include "replay.hpp"

#include <flow/runtime.hpp>
#include <flow/detail/native-wait.hpp>

#include <array>
#include <cstdlib>
#include <memory>

namespace replay {
class vector_service {
public:
  explicit vector_service(int cpu, std::size_t length)
      : values_{std::vector<float>(length), std::vector<float>(length)},
        backing_{nullptr, &std::free} {
    const auto bytes = length * sizeof(float);
    require(root_.configure(2 * bytes, 1, 2).has_value(),
            "cannot configure vector service memory");
    slots_[0] = std::make_unique<flow::memory::unit_slot>(root_);
    slots_[1] = std::make_unique<flow::memory::unit_slot>(root_);
    const std::array requests{
        flow::memory::reserve_request{
            slots_[0].get(), std::as_writable_bytes(std::span{values_[0]}),
            bytes, alignof(float)},
        flow::memory::reserve_request{
            slots_[1].get(), std::as_writable_bytes(std::span{values_[1]}),
            bytes, alignof(float)}};

    std::array<flow::memory::reservation, 2> reserved;

    require(root_.try_reserve(requests, reserved).has_value(),
            "cannot reserve vector service memory");
    for (std::size_t i = 0; i < reserved.size(); ++i)
      leases_[i] = reserved[i].materialize();

    require(reclamation_.start({0, 1}).has_value(),
            "cannot start vector service reclamation");
    flow::runtime_config config{
        .agent_mode = flow::runtime_agent_mode::runtime_owned,
        .cpu = cpu,
        .authorized_threads = 3,
        .development_probe = true,
        .storage = {.account = &root_, .reclamation = &reclamation_},
        .control = &control_};
    auto const layout = flow::runtime_requirements(config);
    require(layout.has_value(), "cannot size vector service runtime");

    void *base{};
    require(::posix_memalign(&base, layout->alignment, layout->bytes) == 0,
            "cannot allocate vector service backing");
    backing_.reset(base);
    config.backing = {static_cast<std::byte *>(base), layout->bytes};

    auto owner = flow::make_runtime(config);
    if (!owner) {
      auto const error = owner.error();

      fail("vector service runtime setup cause=" +
           std::to_string(static_cast<unsigned>(error.cause)) +
           " field=" + std::to_string(static_cast<unsigned>(error.field)) +
           " native=" + std::to_string(error.native_status));
    }

    owner_.emplace(std::move(*owner));
    const auto kernel =
        flow::cpu::register_kernel((**owner_).vector_scheduler(), {});
    require(kernel.has_value(), "cannot register vector service kernel");
    kernel_ = *kernel;
  }

  ~vector_service() {
    (**owner_).request_shutdown(flow::shutdown_mode::drain);
    require((**owner_).join() == flow::runtime_join::joined,
            "vector service did not drain");
    owner_.reset();
    require(reclamation_.finish().has_value(),
            "vector service reclamation could not finish");
  }

  void transform(std::span<const std::byte> input, std::span<std::byte> output,
                 clock::time_point limit) {
    for (std::size_t i = 0; i < input.size(); ++i)
      values_[0][i] = std::to_integer<unsigned>(input[i]);

    const flow::cpu::kernel_bindings bindings{
        flow::memory::const_buffer_lease::slice(leases_[0], 0,
                                                input.size() * sizeof(float))
            .value(),
        leases_[1]};

    for (;;) {
      require(clock::now() < limit, "vector service dispatch timed out");
      try {
        auto operation =
            flow::cpu::dispatch((**owner_).vector_scheduler(), *kernel_,
                                bindings, {.scale = 2.0F, .bias = 1.0F});
        require(flow::wait_detail::sync_wait(std::move(operation)).has_value(),
                "vector service dispatch stopped");

        break;
      } catch (flow::cpu::dispatch_error error) {
        require(error == flow::cpu::dispatch_error::busy,
                "vector service dispatch failed");

        std::this_thread::yield();
      }
    }

    output[0] = input[0];
    for (std::size_t i = 1; i < output.size(); ++i)
      output[i] =
          static_cast<std::byte>(static_cast<unsigned>(values_[1][i]) & 255U);

    ++requests;
  }

  std::size_t requests{};

private:
  std::array<std::vector<float>, 2> values_;
  flow::memory::root_account root_;
  std::array<std::unique_ptr<flow::memory::unit_slot>, 2> slots_;
  std::array<flow::memory::lease, 2> leases_;
  flow::memory::reclamation_domain reclamation_;
  flow::runtime_control control_;
  std::unique_ptr<void, decltype(&std::free)> backing_;
  std::optional<flow::runtime_owner> owner_;
  std::optional<flow::cpu::kernel_handle> kernel_;
};
} // namespace replay
