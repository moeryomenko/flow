#include <boost/ut.hpp>

#include "../../src/memory/diagnostic/perf.hpp"

#include <flow/cpu.hpp>
#include <flow/detail/native-wait.hpp>
#include <flow/hosted.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <span>
#include <thread>

namespace sf = sched_flow;
namespace ex = sf::native_detail;
namespace mem = sf::memory;

int main() {
  using namespace boost::ut;
  const bool configured = sf::perf_obs02::configure_affine_segment(9);

  "affine segment configuration succeeds"_test = [configured] {
    expect(configured);
  };
  if (!configured)
    return cfg<override>.run();

  ex::fixed_thread_pool pool{1, 4, ex::fixed_pool_placement::pinned_vector};
  auto scheduler = pool.get_vector_scheduler();

  auto handle = sf::cpu::register_kernel(
      scheduler, {.stores = sf::cpu::store_mode::streaming});
  if (!handle)
    return 77;

  "streaming dispatch respects segment alignment"_test = [&] {
    constexpr std::size_t n = 8192;

    alignas(64) std::array<float, n> input{}, output{};
    input.fill(2.0F);

    mem::root_account root;
    expect(fatal(static_cast<bool>(
        root.configure(sizeof(input) + sizeof(output), sizeof(float), 2))));

    mem::unit_slot first(root), second(root);
    const std::array requests{
        mem::reserve_request{&first, std::as_writable_bytes(std::span{input}),
                             sizeof(input), 64},
        mem::reserve_request{&second, std::as_writable_bytes(std::span{output}),
                             sizeof(output), 64}};

    std::array<mem::reservation, 2> reservations;
    expect(fatal(static_cast<bool>(root.try_reserve(requests, reservations))));

    auto in = reservations[0].materialize();
    auto out = reservations[1].materialize();

    auto read = mem::const_buffer_lease::slice(in, 0, sizeof(input));

    expect(fatal(static_cast<bool>(read)));

    bool completed = false;

    for (unsigned attempt = 0; attempt < 1000 && !completed; ++attempt) {
      try {
        auto source = sf::cpu::dispatch(scheduler, *handle, {*read, out},
                                        {.scale = 1.0F, .bias = 1.0F});
        completed = sf::wait_detail::sync_wait(std::move(source)).has_value();
      } catch (sf::cpu::dispatch_error error) {
        expect(fatal(error == sf::cpu::dispatch_error::busy));

        std::this_thread::yield();
      }
    }

    pool.finish();
    pool.join();

    expect(completed && std::ranges::all_of(
                            output, [](float value) { return value == 3.0F; }));
  };

  return cfg<override>.run();
}
