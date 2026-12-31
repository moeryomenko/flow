#include "vector-test.hpp"

#include <flow/execution/hosted.hpp>

#include <boost/ut.hpp>

#include <array>
#include <concepts>
#include <cstdint>
#include <cstdio>
#include <expected>
#include <limits>
#include <span>
#include <tuple>
#include <utility>

namespace {
namespace ex = flow::execution;
namespace cpu = flow::cpu;
namespace mem = flow::memory;
using namespace boost::ut;
using result = std::expected<cpu::probe_pair, cpu::kernel_error>;
static_assert(
    std::same_as<decltype(ex::register_probe_pair(
                     std::declval<const ex::vector_scheduler &>(), 16, 4)),
                 result>);
static_assert(noexcept(ex::register_probe_pair(
    std::declval<const ex::vector_scheduler &>(), 16, 4)));
static_assert(!std::invocable<decltype(ex::register_probe_pair),
                              ex::task_pool_scheduler, unsigned, unsigned>);

template <class Tag, class S, class E>
concept publishes = requires(const S &s, const E &e) {
  ex::get_completion_scheduler<Tag>(ex::get_env(s), e);
};

void boundaries(ex::vector_scheduler ves) {
  for (auto [hops, rounds] : {std::pair{1U, 1U}, std::pair{64U, 8U}}) {
    auto actual = ex::register_probe_pair(ves, hops, rounds);
    auto native = cpu::register_probe_pair(kernel_resource(ves), hops, rounds);
    expect(actual.has_value() == native.has_value());
    if (!native)
      expect(!actual && actual.error() == native.error());
  }
}

#if defined(__linux__) && defined(__x86_64__)
void exercise(ex::fixed_thread_pool &pool, const cpu::probe_pair &pair,
              cpu::probe_mode mode) {
  const auto ves = pool.get_vector_scheduler();
  ex::fixed_thread_pool other{1, 2};
  auto env = ex::env{ex::prop{ex::get_scheduler, other.get_scheduler()},
                     ex::prop{ex::get_vector_scheduler, ves}};

  constexpr unsigned hops = 16;
  using words = std::array<std::uint32_t, 16>;
  constexpr words table{1, 2, 0, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
  constexpr words initial{0, 1, 2, 3, 5, 7, 11, 12, 1, 2, 3, 0, 9, 14, 15, 23};
  std::array<words, 3> data{table, initial, {}};
  data[2].fill(99);

  mem::root_account account;
  expect(account.configure(sizeof(data), 1, 1).has_value() >> fatal);
  mem::unit_slot slot(account);
  mem::reserve_request request{&slot, std::as_writable_bytes(std::span{data}),
                               sizeof(data), alignof(words)};
  mem::reservation reserved;
  expect(account.try_reserve(std::span{&request, 1}, std::span{&reserved, 1})
             .has_value() >>
         fatal);
  auto lease = reserved.materialize();
  auto input = mem::const_buffer_lease::slice(lease, 0, sizeof(words));
  auto starts =
      mem::const_buffer_lease::slice(lease, sizeof(words), sizeof(words));
  auto output = lease.slice(2 * sizeof(words), sizeof(words),
                            mem::access_mode::read_write);
  expect(bool(input && starts && output) >> fatal);
  cpu::kernel_bindings bindings{*input, *output, *starts};

  auto rejected =
      ex::dispatch(other.get_vector_scheduler(), pair.select(mode), bindings);
  try {
    ex::sync_wait(rejected);
    expect(false);
  } catch (cpu::dispatch_error error) {
    expect(error == cpu::dispatch_error::wrong_pool);
  }

  auto work = ex::read_env(ex::get_vector_scheduler) |
              ex::let_value([&](ex::vector_scheduler selected) {
                auto registered = ex::register_probe_pair(selected, hops, 4);
                expect(bool(registered) >> fatal);
                auto dispatch =
                    ex::dispatch(selected, registered->select(mode), bindings);
                using S = decltype(dispatch);
                static_assert(!publishes<ex::set_error_t, S, decltype(env)>);
                static_assert(!publishes<ex::set_stopped_t, S, decltype(env)>);
                expect(ex::get_completion_scheduler<ex::set_value_t>(
                           ex::get_env(dispatch), env) == ves);
                return std::move(dispatch) | ex::let_value([] {
                         return ex::read_env(ex::get_start_scheduler);
                       });
              }) |
              ex::write_env(env);
  auto completed = vector_test::submit(pool, std::move(work));
  expect(completed && std::get<0>(*completed) == ves);
  expect(data[0] == table && data[1] == initial);
  for (std::size_t i = 0; i < initial.size(); ++i) {
    auto index = initial[i];
    for (unsigned j = 0; j < hops && index < table.size(); ++j)
      index = table[index];
    expect(data[2][i] == (index < table.size()
                              ? index
                              : std::numeric_limits<std::uint32_t>::max()));
  }
  const auto reference = data;
  data[2].fill(99);
  auto direct = ex::dispatch_on_vector(pair.select(mode), bindings);
  expect(bool(vector_test::submit(pool, direct | ex::write_env(env))));
  expect(data == reference);
  data[2].fill(99);
  auto pipeline =
      ex::just(bindings) | ex::dispatch_on_vector(pair.select(mode));
  expect(bool(
      vector_test::submit(pool, std::move(pipeline) | ex::write_env(env))));
  expect(data == reference);
  std::puts(mode == cpu::probe_mode::fixed ? "V3 fixed dispatched"
                                           : "V3 refill dispatched");
}
#endif
} // namespace

int main(int argc, char **argv) {
  if (argc == 3)
    if (std::string_view(argv[1]) == "--hardware")
      return vector_test::hardware(argv[2], [] {
        "V3 both vector kernels execute against the same oracle"_test = [] {
#if defined(__linux__) && defined(__x86_64__)
          ex::fixed_thread_pool pool{1, 4,
                                     ex::fixed_pool_placement::pinned_vector};
          auto ves = pool.get_vector_scheduler();
          boundaries(ves);
          auto pair = ex::register_probe_pair(ves, 16, 4);
          expect(bool(pair) >> fatal);
          exercise(pool, *pair, cpu::probe_mode::fixed);
          exercise(pool, *pair, cpu::probe_mode::refill);
#else
    expect(false);
#endif
        };
      });
  if (argc != 1)
    return 2;

  "V1 explicit vector property preserves task scheduler"_test = [] {
    ex::fixed_thread_pool pool{1, 2}, other{1, 2};
    auto task = pool.get_scheduler();
    auto ves = other.get_vector_scheduler();
    auto work = ex::when_all(ex::read_env(ex::get_scheduler),
                             ex::read_env(ex::get_vector_scheduler)) |
                ex::write_env(ex::env{ex::prop{ex::get_scheduler, task},
                                      ex::prop{ex::get_vector_scheduler, ves}});
    auto r = ex::sync_wait(std::move(work));
    expect(r && std::get<0>(*r) == task && std::get<1>(*r) == ves);
  };

  "V2 invalid shapes and portable pool"_test = [] {
    ex::fixed_thread_pool pool{1, 2, ex::fixed_pool_placement::portable};
    auto ves = pool.get_vector_scheduler();
    for (auto [h, r] :
         {std::pair{0U, 1U}, {65U, 1U}, {1U, 0U}, {8U, 9U}, {3U, 4U}}) {
      auto pair = ex::register_probe_pair(ves, h, r);
      expect(!pair && pair.error() == cpu::kernel_error::invalid_manifest);
    }
    boundaries(ves);
    auto pair = ex::register_probe_pair(ves, 16, 4);
    expect(!pair && pair.error() == cpu::kernel_error::unsupported);
  };
}
