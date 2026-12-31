#include "../consumer/test-latch.hpp"
#include "platform.hpp"

#include <flow/cpu.hpp>
#include <flow/cpu/adaptive.hpp>

#include <boost/ut.hpp>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <optional>
#include <semaphore>
#include <source_location>
#include <string_view>
#include <thread>

#if defined(__linux__) && defined(__x86_64__)
#include <sched.h>
#include <sys/mman.h>
#include <unistd.h>
#include <xmmintrin.h>
#endif

namespace {
namespace cpu = flow::cpu;
namespace ex = flow::native_detail;
namespace memory = flow::memory;

void check(bool value,
           std::source_location where = std::source_location::current()) {
  if (!value) {
    std::fprintf(stderr, "check failed at line %u\n", where.line());
    std::abort();
  }
}

void verify(bool value,
            std::source_location where = std::source_location::current()) {
  boost::ut::expect(value);
  check(value, where);
}

void qualification() {
  using namespace cpu::kernels;
  using enum cpu::vector_status;
  std::array<std::string_view, 3> files{"0,1", "0-1", "2"};
  auto reader = [](int id, void *data) -> std::optional<std::string_view> {
    return static_cast<std::string_view *>(data)[id];
  };
  std::vector<int> chosen;
  auto select = [&](std::span<const int> mask) {
    return select_cores(mask, 2, chosen, reader, files.data());
  };
  verify(select({}).status == affinity_unavailable);
  verify(select(std::array{0}).status == insufficient_cores);
  verify(select(std::array{0, 1}).status == insufficient_cores);
  auto valid = select(std::array{0, 1, 2});
  verify(valid.status == ready && chosen == std::vector<int>{0, 2});
  using result = std::expected<capabilities, cpu::vector_status>;
  for (auto failure : {bind_failed, mask_mismatch}) {
    auto q = check_workers(valid, chosen, cpu::vector_isa::avx2,
                           [=](int id) -> result {
                             if (id == 2)
                               return std::unexpected(failure);
                             return capabilities{true, false, false};
                           });
    verify(q.status == failure && q.verified == 1);
  }
  auto good =
      check_workers(valid, chosen, cpu::vector_isa::avx2, [](int) -> result {
        return capabilities{true, false, false};
      });
  verify(good.status == ready && good.verified == 2);
  auto missing = [](int, void *) -> std::optional<std::string_view> {
    return std::nullopt;
  };
  verify(select_cores(std::array{0}, 1, chosen, missing, nullptr).status ==
         topology_unavailable);
  for (auto bad : {"", "0", "2,", "2-1", "1-2", "2x"}) {
    files[2] = bad;
    verify(select(std::array{0, 2}).status == invalid_topology);
  }
  verify(cpu::qualify_vector_pool(0, cpu::vector_isa::avx2).status ==
         invalid_request);
}

void policy() {
  qualification();
  using namespace cpu::kernels;
  using enum cpu::vector_isa;
  constexpr auto basic_avx = (1U << 26U) | (1U << 27U) | (1U << 28U);
  constexpr auto basic_fma = basic_avx | (1U << 12U);
  constexpr auto extended = (1U << 5U) | (1U << 16U);
  verify(!supported(decode(basic_avx ^ (1U << 27U), extended, 0xe6), avx2));
  verify(!supported(decode(basic_avx, extended, 0x02), avx2));
  verify(supported(decode(basic_avx, extended, 0x06), avx2));
  verify(!supported(decode(basic_avx, extended, 0xe6), avx2_fma));
  verify(supported(decode(basic_fma, extended, 0x06), avx2_fma));
  verify(!supported(decode(basic_fma, extended, 0x66), avx512f));
  verify(!supported(decode(basic_avx, extended, 0xe6), avx512f));
  verify(supported(decode(basic_fma, extended, 0xe6), avx512f));
  verify(!supported(capabilities{false, true, true}, avx512f));
  auto const mixed = intersect(decode(basic_fma, extended, 0xe6),
                               decode(basic_avx, extended, 0x06));
  verify(supported(mixed, avx2) && !supported(mixed, avx2_fma) &&
         !supported(mixed, avx512f));

  ex::fixed_thread_pool pool{1, 2};
  for (auto shape :
       {std::array{0U, 1U}, std::array{64U, 9U}, std::array{16U, 0U},
        std::array{2U, 3U}, std::array{257U, 1U}, std::array{16U, 257U}}) {
    auto pair = cpu::register_probe_pair(pool.get_vector_scheduler(), shape[0],
                                         shape[1]);
    verify(!pair && pair.error() == cpu::kernel_error::invalid_manifest);
  }
  auto handle = cpu::register_kernel(pool.get_vector_scheduler(), {});
  verify(!handle && handle.error() == cpu::kernel_error::unsupported);
  auto invalid =
      cpu::register_kernel(pool.get_vector_scheduler(), {.isa = avx2_fma});
  verify(!invalid && invalid.error() == cpu::kernel_error::invalid_manifest);
  invalid = cpu::register_kernel(pool.get_vector_scheduler(),
                                 {.kind = cpu::kernel_kind::probe_u32});
  verify(!invalid && invalid.error() == cpu::kernel_error::invalid_manifest);
  invalid = cpu::register_kernel(pool.get_vector_scheduler(),
                                 {.kind = cpu::kernel_kind::probe_refill_u32,
                                  .probe_hops = 7,
                                  .probe_rounds_per_segment = 2,
                                  .prefetch_next = true});
  verify(!invalid && invalid.error() == cpu::kernel_error::invalid_manifest);
  constexpr auto kind = cpu::kernel_kind::positive_square_sum_i32;
  for (auto manifest :
       {cpu::kernel_manifest{.kind = kind, .isa = avx512f},
        cpu::kernel_manifest{.kind = kind,
                             .numerical = cpu::numerical_mode::fused},
        cpu::kernel_manifest{.kind = kind,
                             .stores = cpu::store_mode::streaming},
        cpu::kernel_manifest{.kind = kind, .probe_hops = 1},
        cpu::kernel_manifest{.kind = kind, .probe_rounds_per_segment = 1},
        cpu::kernel_manifest{.kind = kind, .prefetch_next = true}}) {
    invalid = cpu::register_kernel(pool.get_vector_scheduler(), manifest);
    verify(!invalid && invalid.error() == cpu::kernel_error::invalid_manifest);
  }
}

enum class signal { none, value, stopped, other_error, busy };
struct observation {
  std::binary_semaphore done{0};
  std::binary_semaphore *release{};
  flow_test::test_latch *left{};
  signal result{};
  cpu::dispatch_error error{};
  int cpu{-1};
  unsigned mxcsr{};
};

struct receiver {
  using receiver_concept = ex::receiver_t;
  observation *out;
  flow::inplace_stop_source *source{};
  unsigned *polls{};
  unsigned stop_at{};

  struct scripted_token {
    flow::inplace_stop_source *source;
    unsigned *polls;
    unsigned stop_at;

    template <class Callback>
    using callback_type = flow::inplace_stop_callback<Callback>;

    bool stop_possible() const noexcept { return source != nullptr; }
    bool stop_requested() const noexcept {
      if (polls != nullptr && ++*polls == stop_at)
        check(source->request_stop());
      return source && source->stop_requested();
    }
    bool operator==(const scripted_token &) const noexcept = default;
  };

  struct env {
    scripted_token token;
    auto query(flow::get_stop_token_t) const noexcept { return token; }
  };
  auto get_env() const noexcept { return env{{source, polls, stop_at}}; }

  void set_value() && noexcept { complete(signal::value); }
  void set_stopped() && noexcept { complete(signal::stopped); }
  void set_error(cpu::dispatch_error error) && noexcept {
    out->error = error;
    complete(error == cpu::dispatch_error::busy ? signal::busy
                                                : signal::other_error);
  }
  void complete(signal result) const noexcept {
    auto *release = out->release;
    auto *left = out->left;
    out->result = result;
#if defined(__linux__) && defined(__x86_64__)
    out->cpu = sched_getcpu();
    out->mxcsr = _mm_getcsr();
#endif
    out->done.release();
    if (release != nullptr && result == signal::value) {
      release->acquire();
      left->count_down();
    }
  }
};

struct fallback_receiver : receiver {
  void set_error(ex::fixed_pool_error error) && noexcept {
    check(error == ex::fixed_pool_error::busy);
    complete(signal::busy);
  }
};

void explicit_task_fallback() {
  ex::fixed_thread_pool pool{1, 2};
  auto const ts = pool.get_scheduler();
  unsigned value{};

  for (;;) {
    observation result;
    auto scalar = ex::then(ex::schedule(ts), [&]() noexcept { value = 42; });
    auto operation =
        ex::connect(std::move(scalar), fallback_receiver{{&result}});
    ex::start(operation);
    result.done.acquire();
    if (result.result == signal::busy)
      continue;
    verify(result.result == signal::value && value == 42);
    break;
  }
}

#if defined(__linux__) && defined(__x86_64__)
memory::lease retain(memory::unit_slot &slot, memory::root_account &root,
                     std::span<std::byte> bytes, std::size_t alignment = 4) {
  memory::reserve_request request{&slot, bytes, bytes.size(), alignment};
  memory::reservation reserved;
  verify(root.try_reserve(std::span(&request, 1), std::span(&reserved, 1))
             .has_value());
  return reserved.materialize();
}

memory::const_buffer_lease read_slice(memory::lease const &parent,
                                      std::size_t offset, std::size_t bytes) {
  auto slice = memory::const_buffer_lease::slice(parent, offset, bytes);
  verify(slice.has_value());

  return std::move(*slice);
}

void run(cpu::vector_scheduler scheduler, cpu::kernel_handle kernel,
         cpu::kernel_bindings const &bindings, observation &out,
         cpu::dispatch_options options = {},
         flow::inplace_stop_source *stop = nullptr, unsigned *polls = nullptr,
         unsigned stop_at = 0) {
  do {
    auto sender = cpu::dispatch(scheduler, kernel, bindings, options);
    verify(ex::get_completion_scheduler<ex::set_value_t>(ex::get_env(sender)) ==
           scheduler);
    auto operation = ex::connect(sender, receiver{&out, stop, polls, stop_at});
    ex::start(operation);
    out.done.acquire();
    if (out.result == signal::busy) {
      verify(polls == nullptr || *polls == 1);
      if (polls != nullptr)
        *polls = 0;
      std::this_thread::yield();
    }
  } while (out.result == signal::busy);
}

void guard_and_numeric(ex::fixed_thread_pool &pool, cpu::kernel_handle avx2,
                       unsigned worker_mxcsr) {
  auto const page_size = static_cast<std::size_t>(sysconf(_SC_PAGESIZE));
  constexpr auto length = 4105U;
  auto const readable =
      ((length * sizeof(float) + page_size - 1) / page_size) * page_size;
  auto const mapped = readable + page_size;
  auto *mapping = mmap(nullptr, mapped, PROT_READ | PROT_WRITE,
                       MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  verify(mapping != MAP_FAILED);
  auto *bytes = static_cast<std::byte *>(mapping);
  verify(mprotect(bytes + readable, page_size, PROT_NONE) == 0);
  auto *elements = reinterpret_cast<float *>(bytes + readable) - length;
  std::ranges::fill_n(elements, length, 1.0F + 0x1p-23F);
  alignas(64) std::array<float, length + 2> output;
  output.fill(55.0F);
  {
    memory::root_account root;
    verify(root.configure(2 * mapped, 1, 2).has_value());
    memory::unit_slot source(root), sink(root);
    auto parent = retain(source, root, {bytes, mapped});
    auto destination =
        retain(sink, root, std::as_writable_bytes(std::span(output)));
    auto input = read_slice(parent, readable - length * sizeof(float),
                            length * sizeof(float));
    auto tail = destination.slice(sizeof(float), length * sizeof(float),
                                  memory::access_mode::read_write);
    verify(tail.has_value());
    cpu::kernel_bindings const bindings{input, *tail};
    observation result;
    auto scheduler = pool.get_vector_scheduler();
    run(scheduler, avx2, bindings, result, {1.0F - 0x1p-23F, -1.0F});
    verify(result.result == signal::value && result.mxcsr == worker_mxcsr);
    verify(std::ranges::all_of(std::span(output).subspan(1, length),
                               [](float x) { return x == 0.0F; }));
    verify(output.front() == 55.0F && output.back() == 55.0F);
    std::puts("native AVX2 split: guarded exact slice, tail and MXCSR");

    auto fma = cpu::register_kernel(scheduler,
                                    {.isa = cpu::vector_isa::avx2_fma,
                                     .numerical = cpu::numerical_mode::fused});
    if (fma) {
      run(scheduler, *fma, bindings, result, {1.0F - 0x1p-23F, -1.0F});
      verify(result.result == signal::value && result.mxcsr == worker_mxcsr);
      verify(std::ranges::all_of(std::span(output).subspan(1, length),
                                 [](float x) { return x == -0x1p-46F; }));
      std::puts("native AVX2/FMA: fused result differs from split");
    }

    auto wide =
        cpu::register_kernel(scheduler, {.isa = cpu::vector_isa::avx512f});
    if (wide) {
      run(scheduler, *wide, bindings, result, {1.0F - 0x1p-23F, -1.0F});
      verify(result.result == signal::value && result.mxcsr == worker_mxcsr);
      verify(std::ranges::all_of(std::span(output).subspan(1, length),
                                 [](float x) { return x == 0.0F; }));
      std::puts("native AVX-512F split: guarded exact slice and tail");
    }

    // The executing thread inherited flush-to-zero and DAZ. The kernel does
    // not inherit either, and must restore both before unrelated receiver work.
    elements[0] = std::numeric_limits<float>::denorm_min();
    run(scheduler, avx2, bindings, result, {2.0F, 0.0F});
    verify(result.result == signal::value && result.mxcsr == worker_mxcsr);
    verify(output[1] == 2.0F * std::numeric_limits<float>::denorm_min());

    auto overlapping =
        read_slice(destination, sizeof(float), length * sizeof(float));
    run(scheduler, avx2, {overlapping, *tail}, result);
    verify(result.result == signal::other_error &&
           result.error == cpu::dispatch_error::invalid_bindings);
    auto misaligned = read_slice(parent, readable - length * sizeof(float) - 1,
                                 length * sizeof(float));
    run(scheduler, avx2, {misaligned, *tail}, result);
    verify(result.result == signal::other_error &&
           result.error == cpu::dispatch_error::invalid_bindings);
    ex::fixed_thread_pool other{1, 2};
    run(other.get_vector_scheduler(), avx2, bindings, result);
    verify(result.result == signal::other_error &&
           result.error == cpu::dispatch_error::wrong_pool);
  }
  verify(munmap(mapping, mapped) == 0);
}

void probes(cpu::vector_scheduler scheduler) {
  constexpr auto terminal = std::numeric_limits<std::uint32_t>::max();
  constexpr auto untouched = 99U;
  constexpr auto hops = 7U;
  constexpr auto rounds = 2U;
  constexpr auto segments = (hops + rounds - 1) / rounds;
  constexpr auto group_size = 8U;
  constexpr std::array next{1U, 2U, 0U,  4U, 5U,          6U, 7U,
                            8U, 9U, 13U, 0U, 0x80000000U, 13U};
  constexpr std::array initial{0U, 1U, 2U, 3U,  4U, 5U, 6U, 7U,
                               3U, 0U, 9U, 11U, 2U, 1U, 6U, 7U};
  auto const page_size = static_cast<std::size_t>(sysconf(_SC_PAGESIZE));
  auto const mapped = 3 * page_size;
  auto *mapping =
      mmap(nullptr, mapped, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  verify(mapping != MAP_FAILED);
  auto *readable = static_cast<std::byte *>(mapping) + page_size;
  verify(mprotect(readable, page_size, PROT_READ | PROT_WRITE) == 0);
  auto starts = initial;
  decltype(starts) output;
  decltype(starts) expected;
  std::ranges::transform(initial, expected.begin(), [&](auto index) {
    for (unsigned hop = 0; hop != hops && index < next.size(); ++hop)
      index = next[index];
    return index < next.size() ? index : terminal;
  });
  memory::root_account root;
  verify(root.configure(512, 1, 3).has_value());
  memory::unit_slot next_slot(root), starts_slot(root), output_slot(root);

  for (auto *table_bytes : {readable, readable + page_size - sizeof(next)}) {
    starts = initial;
    std::memcpy(table_bytes, next.data(), sizeof(next));
    auto table = retain(next_slot, root, {table_bytes, sizeof(next)});
    auto from =
        retain(starts_slot, root, std::as_writable_bytes(std::span(starts)));
    auto to =
        retain(output_slot, root, std::as_writable_bytes(std::span(output)));
    auto const input = read_slice(table, 0, sizeof(next));
    auto const bind = [&](std::size_t count) {
      auto const bytes = count * sizeof(std::uint32_t);
      auto destination = to.slice(0, bytes, memory::access_mode::read_write);
      verify(destination.has_value());

      return cpu::kernel_bindings{input, *destination,
                                  read_slice(from, 0, bytes)};
    };

    auto const pair = cpu::register_probe_pair(scheduler, hops, rounds);
    verify(pair.has_value());
    ex::fixed_thread_pool other{1, 1};
    ex::fixed_thread_pool closing{1, 1,
                                  ex::fixed_pool_placement::pinned_vector};
    const auto closed = closing.get_vector_scheduler();
    const auto certificates = cpu::register_probe_pair(closed, hops, rounds);
    verify(certificates.has_value());
    closing.finish();

    for (auto mode : {cpu::probe_mode::fixed, cpu::probe_mode::refill}) {
      const auto frozen = pair->select(mode);
      observation result;
      output.fill(untouched);

      run(other.get_vector_scheduler(), frozen, bind(output.size()), result);
      verify(result.result == signal::other_error &&
             result.error == cpu::dispatch_error::wrong_pool);

      auto invalid = bind(output.size());
      invalid.starts = read_slice(from, 0, sizeof(std::uint32_t));
      run(scheduler, frozen, invalid, result);
      verify(result.result == signal::other_error &&
             result.error == cpu::dispatch_error::invalid_bindings);

      flow::inplace_stop_source before;
      verify(before.request_stop());
      run(scheduler, frozen, bind(output.size()), result, {}, &before);
      verify(result.result == signal::stopped);
      run(closed, certificates->select(mode), bind(output.size()), result);
      verify(result.result == signal::stopped);
      verify(
          std::ranges::all_of(output, [](auto v) { return v == untouched; }));

      // Stop after the first segment and before the next commit.
      flow::inplace_stop_source between;
      unsigned polls{};
      run(scheduler, frozen, bind(output.size()), result, {}, &between, &polls,
          5);
      verify(result.result == signal::stopped && polls == 5);
    }

    for (auto config :
         {cpu::probe_policy{}, cpu::probe_policy{4, 2, 5, 32, 2}}) {
      cpu::probe_selector policy{initial.size(), hops, config};
      for (unsigned i = 0; i != 2 * cpu::probe_selector::pairs + 1; ++i) {
        auto const mode = policy.current();
        auto const frozen = pair->select(mode);
        observation result;
        output.fill(untouched);
        run(scheduler, frozen, bind(output.size()), result);
        verify(result.result == signal::value && output == expected);
        // Same 4% advantage. Only the lower entry threshold should switch.
        verify(policy.observe(mode == cpu::probe_mode::fixed ? 100 : 96, 40));
      }
      auto const winner = config.entry_pct == 4 ? cpu::probe_mode::refill
                                                : cpu::probe_mode::fixed;
      verify(!policy.sampling() && policy.incumbent() == winner);
    }

    auto refill = cpu::register_kernel(
        scheduler, {.kind = cpu::kernel_kind::probe_refill_u32,
                    .probe_hops = hops,
                    .probe_rounds_per_segment = rounds});
    verify(refill.has_value());
    for (std::size_t n = 1; n <= output.size(); ++n) {
      observation result;
      output.fill(untouched);
      run(scheduler, *refill, bind(n), result);
      verify(result.result == signal::value);
      verify(std::ranges::equal(std::span(output).first(n),
                                std::span(expected).first(n)));
      verify(std::ranges::all_of(std::span(output).subspan(n),
                                 [](auto v) { return v == untouched; }));
    }
    {
      starts.fill(0U); // Cycle 0 -> 1 -> 2 -> 0.
      starts[0] = terminal;
      starts[8] = terminal;
      observation result;
      output.fill(untouched);
      flow::inplace_stop_source source;
      unsigned polls{};
      run(scheduler, *refill, bind(output.size()), result, {}, &source, &polls,
          6);
      verify(result.result == signal::stopped && polls == 6);
      for (std::size_t i = 0; i < output.size(); ++i)
        verify(output[i] == ((i == 0 || i == 8) ? terminal : untouched));
    }

    for (bool prefetch : {false, true}) {
      starts = initial;
      auto kernel =
          cpu::register_kernel(scheduler, {.kind = cpu::kernel_kind::probe_u32,
                                           .probe_hops = hops,
                                           .probe_rounds_per_segment = rounds,
                                           .prefetch_next = prefetch});
      verify(kernel.has_value());

      for (std::size_t tail = 1; tail <= group_size; ++tail) {
        auto const count = group_size + tail;
        observation result;
        output.fill(untouched);
        run(scheduler, *kernel, bind(count), result);
        verify(result.result == signal::value);
        verify(std::ranges::equal(std::span(output).first(count),
                                  std::span(expected).first(count)));
        verify(
            std::ranges::all_of(std::span(output).subspan(count),
                                [](auto index) { return index == untouched; }));
      }

      std::ranges::fill(std::span(starts).first(group_size), terminal);
      starts[0] = 0x80000000U;
      starts[1] = static_cast<std::uint32_t>(next.size());
      // One start poll and three polls per finished segment. Stop at
      // entry to the last segment of group one or the first of group two.
      for (unsigned finished : {segments - 1, segments}) {
        auto const stop_at = 1 + 3 * finished + 2;
        observation result;
        output.fill(untouched);
        flow::inplace_stop_source source;
        unsigned polls{};
        run(scheduler, *kernel, bind(output.size()), result, {}, &source,
            &polls, stop_at);
        verify(result.result == signal::stopped && polls == stop_at);
        auto const written = finished == segments ? group_size : 0U;
        verify(
            std::ranges::all_of(std::span(output).first(written),
                                [](auto index) { return index == terminal; }));
        verify(
            std::ranges::all_of(std::span(output).subspan(written),
                                [](auto index) { return index == untouched; }));
      }
    }
  }
  verify(munmap(mapping, mapped) == 0);
  std::puts(
      "native AMAC: guarded masked gathers, demand/prefetch, yields and stop");
}

void reduction(cpu::vector_scheduler scheduler) {
  constexpr auto kind = cpu::kernel_kind::positive_square_sum_i32;
  auto kernel = cpu::register_kernel(scheduler, {.kind = kind});
  verify(kernel.has_value());
  alignas(64) std::array<std::int32_t, 2051> input{};
  alignas(64) std::array<std::uint64_t, 2> output{};
  constexpr std::uint64_t canary = 0xcafe12345678ULL;
  constexpr auto hi = std::numeric_limits<std::int32_t>::max();
  constexpr auto lo = std::numeric_limits<std::int32_t>::min();
  constexpr std::array<std::int32_t, 6> pattern{hi, -2, lo, 0, 3, 5};
  for (std::size_t i = 0; i < input.size(); ++i)
    input[i] = pattern[i % pattern.size()];

  memory::root_account root;
  verify(root.configure(32768, 1, 2).has_value());
  memory::unit_slot from(root), to(root);
  auto in = retain(from, root, std::as_writable_bytes(std::span(input)));
  auto out = retain(to, root, std::as_writable_bytes(std::span(output)), 8);
  auto const target = [&](std::size_t offset, std::size_t bytes) {
    auto dst = out.slice(offset, bytes, memory::access_mode::read_write);
    verify(dst.has_value());
    return *dst;
  };
  auto const bind = [&](std::size_t n) {
    return cpu::kernel_bindings{read_slice(in, 0, n * sizeof(input[0])),
                                target(0, 8)};
  };
  for (auto n : {1U, 7U, 8U, 1023U, 1024U, 1025U, 2051U}) {
    observation result;
    output.fill(canary);
    std::uint64_t expected{};
    for (auto x : std::span(input).first(n)) {
      auto const y = x > 0 ? static_cast<std::uint64_t>(x) : 0U;
      expected += y * y;
    }
    run(scheduler, *kernel, bind(n), result);
    verify(result.result == signal::value);
    verify(output[0] == expected && output[1] == canary);
  }

  output.fill(canary);
  auto const src = read_slice(in, 0, sizeof(input));
  for (auto const &bad :
       {cpu::kernel_bindings{src, target(0, 4)},
        cpu::kernel_bindings{src, target(4, 8)},
        cpu::kernel_bindings{src, target(0, 16)},
        cpu::kernel_bindings{src, target(0, 8), src},
        cpu::kernel_bindings{read_slice(out, 0, 8), target(0, 8)}}) {
    observation result;
    run(scheduler, *kernel, bad, result);
    verify(result.result == signal::other_error &&
           result.error == cpu::dispatch_error::invalid_bindings);
  }
  observation stopped;
  flow::inplace_stop_source source;
  unsigned polls{};
  // One start poll and three polls per finished segment.
  run(scheduler, *kernel, bind(input.size()), stopped, {}, &source, &polls, 6);
  verify(stopped.result == signal::stopped && polls == 6);
  verify(output[0] == canary && output[1] == canary);
}

void streaming(cpu::vector_scheduler scheduler, bool two_issuers) {
  constexpr std::size_t elements = 8192;
  alignas(64) std::array<float, elements> input;
  alignas(64) std::array<float, 2 * elements> output;
  input.fill(2.0F);
  output.fill(55.0F);
  memory::root_account root;
  verify(root.configure(sizeof(input) + sizeof(output), 1, 2).has_value());
  memory::unit_slot source(root), sink(root);
  auto from =
      retain(source, root, std::as_writable_bytes(std::span(input)), 64);
  auto to = retain(sink, root, std::as_writable_bytes(std::span(output)), 64);
  auto read = read_slice(from, 0, from.bytes().size());

  auto const variant = [&](cpu::vector_isa isa, cpu::numerical_mode mode) {
    auto kernel = cpu::register_kernel(
        scheduler,
        {.isa = isa, .numerical = mode, .stores = cpu::store_mode::streaming});
    if (!kernel)
      return;
    auto first =
        to.slice(0, elements * sizeof(float), memory::access_mode::read_write);
    auto second = to.slice(elements * sizeof(float), elements * sizeof(float),
                           memory::access_mode::read_write);
    verify(first.has_value() && second.has_value());
    auto misaligned = to.slice(sizeof(float), elements * sizeof(float),
                               memory::access_mode::read_write);
    verify(misaligned.has_value());
    observation a, b;
    run(scheduler, *kernel, {read, *misaligned}, a);
    verify(a.result == signal::other_error &&
           a.error == cpu::dispatch_error::invalid_bindings);
    std::binary_semaphore permit{0};
    flow_test::test_latch left{1};
    a.release = two_issuers ? &permit : nullptr;
    a.left = &left;
    output.fill(55.0F);
    run(scheduler, *kernel, {read, *first}, a, {2.0F, 1.0F});
    verify(a.result == signal::value && a.cpu >= 0);
    verify(std::ranges::all_of(std::span(output).first(elements),
                               [](float x) { return x == 5.0F; }));
    run(scheduler, *kernel, {read, *second}, b, {2.0F, 2.0F});
    verify(b.result == signal::value && b.cpu >= 0);
    verify(std::ranges::all_of(std::span(output).last(elements),
                               [](float x) { return x == 6.0F; }));
    if (two_issuers) {
      verify(a.cpu != b.cpu);
      permit.release();
      left.wait();
    }

    std::printf("native streaming ISA=%u, issuer CPUs %d and %d\n",
                static_cast<unsigned>(isa), a.cpu, b.cpu);
  };
  variant(cpu::vector_isa::avx2, cpu::numerical_mode::split);
  variant(cpu::vector_isa::avx2_fma, cpu::numerical_mode::fused);
  variant(cpu::vector_isa::avx512f, cpu::numerical_mode::split);
}
#endif
} // namespace

int main(int argc, char **argv) {
  check(argc == 2);
  using namespace boost::ut;
  if (std::string_view(argv[1]) == "policy") {
    [[maybe_unused]] suite kernel_policy = [] {
      "kernels/capability and manifest policy"_test = policy;

      "kernels/explicit task fallback"_test = explicit_task_fallback;
    };

    return cfg<override>.run();
  }
#if defined(__linux__) && defined(__x86_64__)
  if (!cpu::kernels::distinct_cpus(1).empty()) {
    unsigned previous = _mm_getcsr();
    auto const worker_mxcsr = previous | 0xe040U;
    _mm_setcsr(worker_mxcsr);
    auto const two_issuers = !cpu::kernels::distinct_cpus(2).empty();
    ex::fixed_thread_pool pool{two_issuers ? 2U : 1U, 4,
                               ex::fixed_pool_placement::pinned_vector};
    _mm_setcsr(previous);
    auto scheduler = pool.get_vector_scheduler();
    auto avx2 = cpu::register_kernel(scheduler, {});
    if (avx2) {
      "kernels/guarded numeric and ISA dispatch"_test = [&] {
        guard_and_numeric(pool, *avx2, worker_mxcsr);
      };

      "kernels/guarded probe and cancellation"_test = [&] {
        probes(scheduler);
      };

      "kernels/segmented integer reduction and stop"_test = [&] {
        reduction(scheduler);
      };

      "kernels/streaming dispatch"_test = [&] {
        streaming(scheduler, two_issuers);
      };

      return cfg<override>.run();
    }
  }
#endif
  std::puts("native AVX2 placement unavailable; no ISA object executed");

  return 77;
}
