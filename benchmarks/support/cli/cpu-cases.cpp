#include "cpu-cases.hpp"

#include <flow/cpu.hpp>
#include <flow/hosted.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <semaphore>
#include <span>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>

namespace flow::bench::cli {
namespace {
namespace sf = sched_flow;
namespace native = sf::native_detail;
namespace cpu = sf::cpu;
namespace memory = sf::memory;
using namespace std::chrono_literals;

struct completion {
  std::binary_semaphore done{0};
  bool success{};
  bool busy{};
};

struct receiver {
  using receiver_concept = native::receiver_t;
  completion *result;
  auto get_env() const noexcept { return native::empty_env{}; }
  void set_value() && noexcept {
    result->success = true;
    result->done.release();
  }
  void set_stopped() && noexcept { result->done.release(); }
  void set_error(cpu::dispatch_error error) && noexcept {
    result->busy = error == cpu::dispatch_error::busy;
    result->done.release();
  }
  void set_error(native::fixed_pool_error error) && noexcept {
    result->busy = error == native::fixed_pool_error::busy;
    result->done.release();
  }
};

template <class MakeSender> bool wait(MakeSender make_sender) {
  for (;;) {
    completion result;
    auto operation = native::connect(make_sender(), receiver{&result});
    native::start(operation);
    result.done.acquire();

    if (!result.busy)
      return result.success;

    std::this_thread::yield();
  }
}

memory::lease retain(memory::root_account &account, memory::unit_slot &slot,
                     std::span<float> data) {
  auto bytes = std::as_writable_bytes(data);
  memory::reserve_request request{&slot, bytes, bytes.size(), alignof(float)};

  memory::reservation reserved;
  if (!account.try_reserve(std::span{&request, 1}, std::span{&reserved, 1}))
    throw std::runtime_error("could not reserve vector benchmark buffers");

  return reserved.materialize();
}

std::vector<case_result> vector_case(std::uint64_t seed) {
#if defined(__linux__) && defined(__x86_64__)
  native::fixed_thread_pool pool(1, 8,
                                 native::fixed_pool_placement::pinned_vector);
  auto scheduler = pool.get_vector_scheduler();

  const auto kernel = cpu::register_kernel(scheduler, {});
  if (!kernel)
    throw std::system_error(std::make_error_code(std::errc::not_supported),
                            "pinned worker cannot certify AVX2 affine kernel");

  constexpr std::size_t count = 1024;

  std::array<float, count> input{}, output{};
  for (std::size_t i = 0; i != count; ++i)
    input[i] = static_cast<float>((i + seed % 1024) % 1024);

  memory::root_account account;
  if (!account.configure(sizeof(input) + sizeof(output), 1, 2))
    throw std::runtime_error("could not configure vector benchmark account");

  memory::unit_slot source(account), sink(account);
  auto from = retain(account, source, input);
  auto to = retain(account, sink, output);

  auto source_slice = memory::const_buffer_lease::slice(from, 0, sizeof(input));

  auto sink_slice =
      to.slice(0, sizeof(output), memory::access_mode::read_write);
  if (!source_slice || !sink_slice)
    throw std::runtime_error("could not bind vector benchmark buffers");

  cpu::kernel_bindings bindings{*source_slice, *sink_slice};

  bool valid = true;

  registry cases;
  cases
      .parallel(std::string(ves_case),
                [&](iteration &iterations) {
                  for (auto step : iterations) {
                    consume(step.worker_index());

                    valid &= wait([&] {
                      return cpu::dispatch(scheduler, *kernel, bindings,
                                           {2.0F, 1.0F});
                    });
                  }
                })
      .threads({1})
      .flow_workers(1)
      .repetitions(3)
      .warmup(10ms)
      .verify([&] {
        for (std::size_t i = 0; i != count; ++i)
          valid &= output[i] == input[i] * 2.0F + 1.0F;

        if (!valid)
          throw std::runtime_error("vector affine result mismatch");
      });

  return cases.run();
#else
  static_cast<void>(seed);
  throw std::system_error(
      std::make_error_code(std::errc::not_supported),
      "vector benchmark requires Linux x86-64 pinned workers");
#endif
}

} // namespace

std::vector<case_result> run_cpu_case(std::string_view id, std::uint64_t seed) {
  if (id == ves_case)
    return vector_case(seed);

  registry cases;

  if (id == cpu_case) {
    native::fixed_thread_pool pool(1, 8);
    auto scheduler = pool.get_scheduler();

    std::uint64_t value = seed;

    bool valid = true;
    cases
        .parallel(std::string(id),
                  [&](iteration &iterations) {
                    for (auto step : iterations) {
                      consume(step.worker_index());

                      const auto expected = value + 1;
                      valid &=
                          wait([&] {
                            return native::then(native::schedule(scheduler),
                                                [&]() noexcept { ++value; });
                          }) &&
                          value == expected;
                    }
                  })
        .threads({1})
        .flow_workers(1)
        .repetitions(3)
        .warmup(10ms)
        .verify([&] {
          if (!valid)
            throw std::runtime_error("CPU task did not complete correctly");
        });

    return cases.run();
  }
  if (id == parallel_case) {
    native::fixed_thread_pool pool(2, 64);
    auto scheduler = pool.get_scheduler();

    std::atomic<bool> valid{true};
    cases
        .parallel(std::string(id),
                  [&](iteration &iterations) {
                    std::uint64_t value = seed;

                    for (auto step : iterations) {
                      consume(step.worker_index());

                      const auto expected = value + 1;
                      if (!wait([&] {
                            return native::then(native::schedule(scheduler),
                                                [&]() noexcept { ++value; });
                          }) ||
                          value != expected)
                        valid.store(false, std::memory_order_relaxed);
                    }
                  })
        .threads({2})
        .flow_workers(2)
        .repetitions(3)
        .warmup(10ms)
        .verify([&] {
          if (!valid.load(std::memory_order_relaxed))
            throw std::runtime_error(
                "parallel tasks did not complete correctly");
        });

    return cases.run();
  }

  throw std::runtime_error("unknown CPU case: " + std::string(id));
}
} // namespace flow::bench::cli
