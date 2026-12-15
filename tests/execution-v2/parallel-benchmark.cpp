#include <sched-flow/v2/execution.hpp>

#if defined(SCHED_FLOW_BENCH_POOL_SETTINGS)
#include "../../src/execution/parallel-pool.hpp"
#endif

#include <algorithm>
#include <array>
#include <barrier>
#include <charconv>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <exception>
#include <execution>
#include <iostream>
#include <latch>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <semaphore>
#include <span>
#include <stdexcept>
#include <stop_token>
#include <string_view>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

namespace {

namespace ex = sched_flow::v2::execution;
namespace th = sched_flow::v2::this_thread;
using clock_type = std::chrono::steady_clock;

#if defined(SCHED_FLOW_BENCH_POOL_SETTINGS)
std::shared_ptr<ex::detail::parallel_pool> calibration_pool;
#endif

struct options {
  std::string_view workload = "schedule";
  std::string_view form = "indexed";
  std::size_t count = 10'000;
  std::size_t shape = 1024;
  std::size_t cost = 1;
  std::size_t producers = 1;
  std::size_t outstanding = 1;
  std::size_t seed = 42;
  std::size_t delay_us = 1000;
#if defined(SCHED_FLOW_BENCH_POOL_SETTINGS)
  std::size_t workers = 8;
  std::size_t capacity = 1024;
  ex::detail::bulk_tuning tuning;
#endif
};

std::size_t number(std::string_view value) {
  std::size_t n;

  const auto [end, error] =
      std::from_chars(value.data(), value.data() + value.size(), n);
  if (error != std::errc{} || end != value.data() + value.size())
    throw std::invalid_argument("expected an unsigned integer");

  return n;
}

options parse(int argc, char **argv) {
  options result;

  if (argc % 2 == 0)
    throw std::invalid_argument("expected option-value pairs");
  for (int i = 1; i < argc; i += 2) {
    const std::string_view key = argv[i];

    const std::string_view value = argv[i + 1];
    if (key == "--case")
      result.workload = value;
    else if (key == "--form")
      result.form = value;
    else if (key == "--count")
      result.count = number(value);
    else if (key == "--shape")
      result.shape = number(value);
    else if (key == "--cost")
      result.cost = number(value);
    else if (key == "--producers")
      result.producers = number(value);
    else if (key == "--outstanding")
      result.outstanding = number(value);
    else if (key == "--seed")
      result.seed = number(value);
    else if (key == "--delay-us")
      result.delay_us = number(value);
#if defined(SCHED_FLOW_BENCH_POOL_SETTINGS)
    else if (key == "--workers")
      result.workers = number(value);
    else if (key == "--capacity")
      result.capacity = number(value);
    else if (key == "--small-limit")
      result.tuning.small_limit = number(value);
    else if (key == "--chunks-per-agent")
      result.tuning.chunks_per_agent = number(value);
    else if (key == "--guided")
      result.tuning.partition = number(value) == 0
                                    ? ex::detail::partition_kind::fixed
                                    : ex::detail::partition_kind::guided;
#endif
    else
      throw std::invalid_argument("unknown option");
  }

  if (result.count == 0 || result.count > 1'000'000 || result.cost == 0 ||
      result.cost > 1'000'000 || result.producers == 0 ||
      result.producers > 16 || result.outstanding == 0 ||
      result.outstanding > 32 || result.delay_us > 1'000'000 ||
      result.shape > (128U << 20U) / sizeof(std::uint64_t) ||
      (result.form != "indexed" && result.form != "chunked" &&
       result.form != "unchunked"))
    throw std::invalid_argument("benchmark parameter outside its range");

  return result;
}

enum class channel { value, stopped, full, busy, error, count };

channel classify(std::exception_ptr error) noexcept {
  try {
    std::rethrow_exception(error);
  } catch (const std::runtime_error &failure) {
    const std::string_view message = failure.what();
    if (message == "parallel scheduler queue is full")
      return channel::full;
    if (message == "parallel scheduler publication is busy")
      return channel::busy;
  } catch (...) {
  }

  return channel::error;
}

auto nanos(clock_type::duration duration) noexcept {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(duration).count();
}

struct sample {
  clock_type::time_point started;
  std::int64_t elapsed;
  channel result;
};

template <class Sender> sample wait(Sender source) {
  const auto begin = clock_type::now();

  auto result = channel::error;
  try {
    result =
        th::sync_wait(std::move(source)) ? channel::value : channel::stopped;
  } catch (...) {
    result = classify(std::current_exception());
  }

  return {begin, nanos(clock_type::now() - begin), result};
}

struct outstanding_gate {
  std::mutex mutex;
  std::condition_variable changed;
  std::size_t retired = 0;
};

struct schedule_receiver {
  using receiver_concept = ex::receiver_tag;
  sample *measurement;
  outstanding_gate *done;

  ex::env<> get_env() const noexcept { return ex::env<>{}; }
  void set_value() && noexcept { complete(channel::value); }
  void set_stopped() && noexcept { complete(channel::stopped); }
  void set_error(std::exception_ptr error) && noexcept {
    complete(classify(std::move(error)));
  }

private:
  void complete(channel result) noexcept {
    measurement->elapsed = nanos(clock_type::now() - measurement->started);
    measurement->result = result;
    auto &gate = *done;

    const std::lock_guard lock(gate.mutex);
    ++gate.retired;
    gate.changed.notify_one();
  }
};

void produce(const ex::parallel_scheduler &scheduler, std::span<sample> samples,
             std::size_t outstanding) {
  const auto sender = ex::schedule(scheduler);

  using operation = ex::connect_result_t<decltype(sender), schedule_receiver>;

  alignas(operation) std::byte slots[32][sizeof(operation)];

  outstanding_gate done;

  for (std::size_t begin = 0; begin != samples.size();) {
    const auto count = std::min(outstanding, samples.size() - begin);

    std::array<operation *, 32> operations;

    for (std::size_t i = 0; i != count; ++i) {
      auto &target = samples[begin + i];
      operations[i] = ::new (static_cast<void *>(slots[i]))
          operation(ex::connect(sender, schedule_receiver{&target, &done}));
      target.started = clock_type::now();

      ex::start(*operations[i]);
    }
    {
      std::unique_lock lock(done.mutex);
      done.changed.wait(lock, [&] { return done.retired == count; });

      done.retired = 0;
    }

    for (std::size_t i = 0; i != count; ++i)
      std::destroy_at(operations[i]);

    begin += count;
  }
}

void concurrent(const ex::parallel_scheduler &scheduler, const options &opt,
                std::vector<sample> &samples) {
  samples.resize(opt.count * opt.producers);

  std::latch gate(1);

  std::vector<std::jthread> threads;
  threads.reserve(opt.producers);
  try {
    for (std::size_t i = 0; i != opt.producers; ++i) {
      threads.emplace_back([&, i] {
        gate.wait();

        produce(scheduler, std::span(samples).subspan(i * opt.count, opt.count),
                opt.outstanding);
      });
    }
  } catch (...) {
    gate.count_down();
    throw;
  }

  gate.count_down();
}

std::uint64_t mix(std::uint64_t x) noexcept {
  return (x ^ (x >> 17)) * UINT64_C(0xed5ad4bb) + UINT64_C(0xac4c1b51);
}

struct kernel {
  std::uint64_t *output;
  const std::uint64_t *input;
  std::size_t size;
  std::size_t cost;
  std::size_t seed;
  bool skew;

  std::uint64_t evaluate(std::size_t index) const noexcept {
    auto value = (input ? input[index] : index) + seed;

    auto repeats = cost;
    if (skew && (index % 64 == 0 || (index >= size / 4 && index < size / 3)))
      repeats *= 64;

    for (std::size_t i = 0; i != repeats; ++i)
      value = mix(value);

    return value;
  }

  void operator()(std::size_t index) const noexcept {
    output[index] = evaluate(index);
  }
};

struct observed {
  std::vector<sample> main;
  std::vector<sample> short_work;
  std::vector<sample> wake;
  std::uint64_t checksum = 0;
  bool checksum_checked = false;
  std::int64_t preparation_ns = 0;
  std::size_t useful_indices = 0;
};

void bulk_trials(const ex::parallel_scheduler &scheduler, const options &opt,
                 observed &results) {
  const auto preparation = clock_type::now();

  std::vector<std::uint64_t> output(opt.shape);

  std::vector<std::uint64_t> input;
  if (opt.workload == "memory") {
    input.resize(opt.shape);
    for (std::size_t i = 0; i != opt.shape; ++i)
      input[i] = mix(i + opt.seed);
  }

  kernel calculate{output.data(), input.empty() ? nullptr : input.data(),
                   opt.shape,     opt.cost,
                   opt.seed,      opt.workload == "skew"};

  const auto source = ex::schedule(scheduler);

  results.main.reserve(opt.count);
  results.preparation_ns = nanos(clock_type::now() - preparation);

  for (std::size_t attempt = 0; attempt != opt.count; ++attempt) {
    calculate.seed = opt.seed + attempt;

    if (opt.form == "indexed") {
      results.main.push_back(
          wait(source | ex::bulk(std::execution::par, opt.shape, calculate)));
    } else if (opt.form == "unchunked") {
      results.main.push_back(
          wait(source |
               ex::bulk_unchunked(std::execution::par, opt.shape, calculate)));
    } else {
      results.main.push_back(
          wait(source | ex::bulk_chunked(std::execution::par, opt.shape,
                                         [calculate](std::size_t begin,
                                                     std::size_t end) noexcept {
                                           for (auto i = begin; i != end; ++i)
                                             calculate(i);
                                         })));
    }

    if (results.main.back().result == channel::value)
      results.useful_indices += opt.shape;
  }

  const auto validation = clock_type::now();

  if (results.main.back().result == channel::value) {
    std::uint64_t expected = 0;
    for (std::size_t i = 0; i != opt.shape; ++i) {
      expected += calculate.evaluate(i);
      results.checksum += output[i];
    }

    if (results.checksum != expected)
      throw std::runtime_error("unexpected useful-work checksum");

    results.checksum_checked = true;
  }

  results.preparation_ns += nanos(clock_type::now() - validation);
}

// Opt-in: use the same persistent external driver for every delayed trial.
void nested_trials(const ex::parallel_scheduler &scheduler, const options &opt,
                   observed &results) {
  results.main.reserve(opt.count);
  results.wake.reserve(opt.count);
  const bool delayed = opt.workload != "nested";

  ex::run_loop other;

  std::jthread driver;
  if (delayed)
    driver = std::jthread([&] { other.run(); });

  try {
    for (std::size_t i = 0; i != opt.count; ++i) {
      std::optional<sample> wake;

      results.main.push_back(wait(
          ex::schedule(scheduler) | ex::then([&] {
            clock_type::time_point released;
            auto delay = [&] {
              std::this_thread::sleep_for(
                  std::chrono::microseconds(opt.delay_us));

              released = clock_type::now();
            };

            const auto verify = [](const auto &inner) {
              if (!inner || std::get<0>(*inner) != 73)
                throw std::runtime_error("nested useful work missing");
            };
            if (!delayed) {
              verify(th::sync_wait(ex::schedule(scheduler) |
                                   ex::then([] { return 73; })));
            } else if (opt.workload == "nested-publish") {
              verify(th::sync_wait(ex::schedule(other.get_scheduler()) |
                                   ex::let_value([&] {
                                     delay();

                                     return ex::schedule(scheduler) |
                                            ex::then([] { return 73; });
                                   })));
            } else if (opt.workload == "nested-burst") {
              auto inner = th::sync_wait(
                  ex::schedule(other.get_scheduler()) | ex::let_value([&] {
                    delay();

                    return ex::when_all(
                        ex::schedule(scheduler) | ex::then([] { return 1; }),
                        ex::schedule(scheduler) | ex::then([] { return 2; }),
                        ex::schedule(scheduler) | ex::then([] { return 3; }));
                  }));
              if (!inner || *inner != std::tuple{1, 2, 3})
                throw std::runtime_error("nested burst work missing");
            } else {
              verify(th::sync_wait(ex::schedule(other.get_scheduler()) |
                                   ex::then([&] {
                                     delay();
                                     return 73;
                                   })));
            }
            if (delayed)
              wake = sample{released, nanos(clock_type::now() - released),
                            channel::value};
          })));
      if (wake && results.main.back().result == channel::value)
        results.wake.push_back(*wake);
    }
  } catch (...) {
    if (delayed)
      other.finish();

    throw;
  }

  if (delayed) {
    other.finish();

    driver.join();
  }
}

template <class Sender>
sample cancel_trial(Sender sender, std::stop_source &stop,
                    std::binary_semaphore &entered,
                    std::binary_semaphore &resume) {
  outstanding_gate done;

  sample result;
  auto operation =
      ex::connect(ex::write_env(std::move(sender),
                                ex::prop{ex::get_stop_token, stop.get_token()}),
                  schedule_receiver{&result, &done});
  result.started = clock_type::now();
  ex::start(operation);
  if (entered.try_acquire_for(std::chrono::seconds(3))) {
    result.started = clock_type::now();

    stop.request_stop();
  }

  resume.release();

  std::unique_lock lock(done.mutex);
  if (!done.changed.wait_for(lock, std::chrono::seconds(3),
                             [&] { return done.retired == 1; }))
    std::terminate();

  return result;
}

void cancellation(const ex::parallel_scheduler &scheduler, const options &opt,
                  observed &results) {
  if (opt.shape == 0)
    throw std::invalid_argument("stop trial requires a nonempty bulk shape");

  results.main.reserve(opt.count);

  for (std::size_t i = 0; i != opt.count; ++i) {
    std::stop_source stop;

    std::binary_semaphore entered(0), resume(0);
    auto hold_first = [&](std::size_t index) {
      if (index == 0) {
        entered.release();

        resume.acquire();
      }
    };

    const auto source = ex::schedule(scheduler);
    if (opt.form == "unchunked") {
      results.main.push_back(
          cancel_trial(source | ex::bulk_unchunked(std::execution::par,
                                                   opt.shape, hold_first),
                       stop, entered, resume));
    } else {
      results.main.push_back(cancel_trial(
          source | ex::bulk_chunked(std::execution::par, opt.shape,
                                    [&](std::size_t begin, std::size_t) {
                                      hold_first(begin);
                                    }),
          stop, entered, resume));
    }
  }
}

struct allocation_counts {
  std::size_t calls = 0;
  std::size_t bytes = 0;
};

template <class T> struct counting_allocator {
  using value_type = T;
  allocation_counts *counts;

  explicit counting_allocator(allocation_counts &counts) noexcept
      : counts(&counts) {}
  template <class U>
  counting_allocator(const counting_allocator<U> &other) noexcept
      : counts(other.counts) {}

  T *allocate(std::size_t n) {
    ++counts->calls;
    counts->bytes += n * sizeof(T);

    return std::allocator<T>{}.allocate(n);
  }
  void deallocate(T *p, std::size_t n) noexcept {
    std::allocator<T>{}.deallocate(p, n);
  }
  bool operator==(const counting_allocator &) const noexcept = default;
};

template <class Token> struct erasure_receiver {
  using receiver_concept = ex::receiver_tag;
  Token token;
  auto get_env() const noexcept { return ex::prop{ex::get_stop_token, token}; }
  void set_value() && noexcept {}
  void set_stopped() && noexcept {}
  void set_error(const std::exception_ptr &) && noexcept { std::terminate(); }
};

template <class Sender, class Token>
void repeat_schedules(const Sender &source, const Token &token,
                      std::size_t count) {
  for (std::size_t i = 0; i != count; ++i) {
    auto op = ex::connect(source, erasure_receiver<Token>{token});
    ex::start(op);
  }
}

// Keep the typed baseline observable without paying an atomic RMW on each
// inline completion. Only use these receivers with an inline scheduler.
struct timed_inline_receiver {
  using receiver_concept = ex::receiver_tag;
  volatile std::size_t *completed;
  void set_value() && noexcept { *completed = *completed + 1; }
  void set_stopped() && noexcept { std::terminate(); }
  void set_error(const std::exception_ptr &) && noexcept { std::terminate(); }
};

struct inline_timing {
  std::size_t operation_bytes;
  std::int64_t wall_ns;
};

template <class Sender>
inline_timing time_inline(const Sender &source, std::size_t count) {
  volatile std::size_t completed = 0;

  const auto begin = clock_type::now();

  for (std::size_t i = 0; i != count; ++i) {
    auto op = ex::connect(source, timed_inline_receiver{&completed});
    ex::start(op);
  }

  const auto duration = nanos(clock_type::now() - begin);

  if (completed != count)
    throw std::runtime_error("inline timing completion mismatch");

  return {sizeof(ex::connect_result_t<const Sender &, timed_inline_receiver>),
          duration};
}

void erasure(const options &opt) {
  allocation_counts allocations;

  const auto begin = clock_type::now();

  const ex::task_scheduler scheduler(
      ex::inline_scheduler{}, counting_allocator<std::byte>{allocations});
  const auto construction = std::exchange(allocations, {});

  const auto source = ex::schedule(scheduler);

  using receiver = erasure_receiver<ex::never_stop_token>;

  repeat_schedules(source, ex::never_stop_token{}, opt.count);

  const auto schedules = std::exchange(allocations, {});

  auto op = ex::connect(source, receiver{});

  const auto connect = std::exchange(allocations, {});

  ex::start(op);

  const auto start = std::exchange(allocations, {});

  auto bulk = source | ex::bulk(std::execution::par, opt.shape,
                                [](std::size_t) noexcept {});
  static_cast<void>(th::sync_wait(std::move(bulk)));

  const auto bulk_total = std::exchange(allocations, {});

  std::stop_source stop;
  auto stoppable =
      ex::connect(source, erasure_receiver<std::stop_token>{stop.get_token()});

  const auto foreign_stop = std::exchange(allocations, {});

  ex::start(stoppable);

  const auto foreign_start = std::exchange(allocations, {});

  const auto wall_ns = nanos(clock_type::now() - begin);

  auto foreign_bulk = source | ex::bulk(std::execution::par, opt.shape,
                                        [](std::size_t) noexcept {});
  auto bulk_op =
      ex::connect(std::move(foreign_bulk),
                  erasure_receiver<std::stop_token>{stop.get_token()});
  ex::start(bulk_op);

  const auto foreign_bulk_total = std::exchange(allocations, {});

  std::stop_source requested;
  requested.request_stop();
  auto stopped = ex::connect(
      source, erasure_receiver<std::stop_token>{requested.get_token()});

  const auto pre_stop = std::exchange(allocations, {});

  ex::start(stopped);

  const auto pre_stop_start = std::exchange(allocations, {});
  const auto count_schedules = [&](const auto &token) {
    repeat_schedules(source, token, opt.count);
    return std::exchange(allocations, {});
  };

  ex::inplace_stop_source direct;
  const auto direct_counts = count_schedules(direct.get_token());
  const auto inactive_counts = count_schedules(std::stop_token{});
  const auto foreign_counts = count_schedules(stop.get_token());

  // Measure the paths independently of the supplied-allocation counter.
  const auto timed_source =
      ex::schedule(ex::task_scheduler(ex::inline_scheduler{}));
  const auto time_schedules = [&](const auto &token) {
    const auto started = clock_type::now();
    repeat_schedules(timed_source, token, opt.count);

    return nanos(clock_type::now() - started);
  };
  const auto schedule_ns = time_schedules(ex::never_stop_token{});
  const auto direct_ns = time_schedules(direct.get_token());
  const auto inactive_ns = time_schedules(std::stop_token{});
  const auto foreign_ns = time_schedules(stop.get_token());

  const auto typed_source = ex::schedule(ex::inline_scheduler{});
  const auto typed_schedule = time_inline(typed_source, opt.count);
  const auto erased_schedule = time_inline(timed_source, opt.count);

  volatile std::size_t unstarted_completions = 0;

  const auto connect_begin = clock_type::now();

  for (std::size_t i = 0; i != opt.count; ++i) {
    [[maybe_unused]] auto unstarted = ex::connect(
        timed_source, timed_inline_receiver{&unstarted_completions});
  }

  const auto connect_destroy_ns = nanos(clock_type::now() - connect_begin);

  if (unstarted_completions != 0)
    throw std::runtime_error("completion during unstarted timing");

  const auto bulk_budget =
      std::max(std::size_t{1},
               std::size_t{1'000'000} / std::max(opt.shape, std::size_t{1}));
  const auto bulk_count =
      std::min({opt.count, std::size_t{10'000}, bulk_budget});

  volatile std::size_t typed_visits = 0, erased_visits = 0;
  auto typed_bulk_source =
      typed_source |
      ex::bulk(std::execution::par, opt.shape,
               [&](std::size_t) noexcept { typed_visits = typed_visits + 1; });
  auto erased_bulk_source =
      timed_source |
      ex::bulk(std::execution::par, opt.shape, [&](std::size_t) noexcept {
        erased_visits = erased_visits + 1;
      });

  const auto typed_bulk = time_inline(typed_bulk_source, bulk_count);

  const auto erased_bulk = time_inline(erased_bulk_source, bulk_count);
  if (typed_visits != bulk_count * opt.shape ||
      erased_visits != bulk_count * opt.shape)
    throw std::runtime_error("inline timing bulk coverage mismatch");

  std::cout << "{\"case\":\"" << opt.workload << "\",\"count\":" << opt.count
            << ",\"shape\":" << opt.shape
            << ",\"operation_bytes\":" << sizeof(op)
            << ",\"wall_ns\":" << wall_ns;

  const auto write_counts = [](std::string_view key, allocation_counts counts) {
    std::cout << ",\"" << key << "\":[" << counts.calls << ',' << counts.bytes
              << ']';
  };
  write_counts("construction", construction);
  write_counts("all_schedules", schedules);
  write_counts("connect", connect);
  write_counts("start", start);
  write_counts("bulk_with_predecessor", bulk_total);
  write_counts("foreign_stop_connect_supplied_allocator", foreign_stop);
  write_counts("foreign_stop_start_supplied_allocator", foreign_start);
  write_counts("pre_requested_stop_connect_supplied_allocator", pre_stop);
  write_counts("pre_requested_stop_start_supplied_allocator", pre_stop_start);
  write_counts("foreign_bulk_with_predecessor_supplied_allocator",
               foreign_bulk_total);
  write_counts("direct_stop_all_schedules", direct_counts);
  write_counts("inactive_stop_all_schedules", inactive_counts);
  write_counts("foreign_stop_all_schedules", foreign_counts);

  std::cout << ",\"never_stop_wall_ns\":" << schedule_ns
            << ",\"direct_stop_wall_ns\":" << direct_ns
            << ",\"inactive_stop_wall_ns\":" << inactive_ns
            << ",\"foreign_stop_wall_ns\":" << foreign_ns;

  const auto write_inline = [](std::string_view key, inline_timing timing) {
    std::cout << ",\"" << key << "_operation_bytes\":" << timing.operation_bytes
              << ",\"" << key << "_wall_ns\":" << timing.wall_ns;
  };

  std::cout << ",\"erased_connect_destroy_wall_ns\":" << connect_destroy_ns
            << ",\"inline_bulk_count\":" << bulk_count;

  write_inline("typed_inline_schedule", typed_schedule);
  write_inline("erased_inline_schedule", erased_schedule);
  write_inline("typed_inline_bulk", typed_bulk);
  write_inline("erased_inline_bulk", erased_bulk);

  std::cout << "}\n";
}

void print_samples(const std::vector<sample> &samples) {
  std::array<std::size_t, static_cast<std::size_t>(channel::count)> counts{};

  std::uint64_t elapsed = 0;

  for (const auto &point : samples) {
    ++counts[static_cast<std::size_t>(point.result)];
    elapsed += point.elapsed;
  }

  std::cout << "{\"attempts\":" << samples.size() << ",\"value\":" << counts[0]
            << ",\"stopped\":" << counts[1] << ",\"full\":" << counts[2]
            << ",\"busy\":" << counts[3] << ",\"error\":" << counts[4]
            << ",\"elapsed_sum_ns\":" << elapsed << ",\"samples\":[";

  bool comma = false;
  for (const auto &point : samples) {
    if (comma)
      std::cout << ',';

    comma = true;

    std::cout << '[' << point.elapsed << ',' << static_cast<int>(point.result)
              << ']';
  }

  std::cout << "]}";
}

void benchmark(const options &opt) {
  const auto cold_begin = clock_type::now();
#if defined(SCHED_FLOW_BENCH_POOL_SETTINGS)
  calibration_pool = std::make_shared<ex::detail::parallel_pool>(
      opt.workers, opt.capacity, opt.tuning);
#endif
  const auto scheduler = ex::get_parallel_scheduler();
  const auto cold = wait(ex::schedule(scheduler));

  const auto cold_ns = nanos(clock_type::now() - cold_begin);

  for (unsigned i = 0; i != 128; ++i) {
    if (wait(ex::schedule(scheduler)).result != channel::value)
      throw std::runtime_error("warm-up schedule failed");
  }

  observed results;

  const auto started = clock_type::now();

  const auto cpu = std::clock();

  if (opt.workload == "schedule") {
    results.main.reserve(opt.count);
    for (std::size_t i = 0; i != opt.count; ++i)
      results.main.push_back(wait(ex::schedule(scheduler)));
  } else if (opt.workload == "nested" || opt.workload == "nested-publish" ||
             opt.workload == "nested-external" ||
             opt.workload == "nested-burst") {
    nested_trials(scheduler, opt, results);
  } else if (opt.workload == "concurrent") {
    concurrent(scheduler, opt, results.main);
  } else if (opt.workload == "mixed") {
    std::barrier begun(2);
    std::jthread short_work([&](std::stop_token stop) {
      begun.arrive_and_wait();

      while (!stop.stop_requested())
        results.short_work.push_back(wait(ex::schedule(scheduler)));
    });
    begun.arrive_and_wait();

    bulk_trials(scheduler, opt, results);
  } else if (opt.workload == "stop") {
    cancellation(scheduler, opt, results);
  } else if (opt.workload == "idle") {
    std::this_thread::sleep_for(std::chrono::milliseconds(opt.count));
  } else if (opt.workload == "balanced" || opt.workload == "skew" ||
             opt.workload == "memory" || opt.workload == "tiny") {
    bulk_trials(scheduler, opt, results);
  } else {
    throw std::invalid_argument("unknown workload");
  }
  const auto cpu_us = (std::clock() - cpu) * 1'000'000.0 / CLOCKS_PER_SEC;
  const auto wall = nanos(clock_type::now() - started);
  std::cout << "{\"case\":\"" << opt.workload << "\",\"form\":\"" << opt.form
            << "\",\"seed\":" << opt.seed << ",\"shape\":" << opt.shape
            << ",\"delay_us\":" << opt.delay_us << ",\"cost\":" << opt.cost
            << ",\"producers\":" << opt.producers
            << ",\"max_outstanding\":" << opt.outstanding
            << ",\"cold_ns\":" << cold_ns
            << ",\"cold_channel\":" << static_cast<int>(cold.result)
            << ",\"wall_ns\":" << wall << ",\"cpu_us\":" << cpu_us
            << ",\"preparation_ns\":" << results.preparation_ns
            << ",\"useful_indices\":" << results.useful_indices
            << ",\"checksum\":" << results.checksum << ",\"checksum_checked\":"
            << (results.checksum_checked ? "true" : "false") << ",\"main\":";
  print_samples(results.main);

  std::cout << ",\"short\":";

  print_samples(results.short_work);

  std::cout << ",\"wake\":";

  print_samples(results.wake);

  std::cout << "}\n";
}

} // namespace

#if defined(SCHED_FLOW_BENCH_POOL_SETTINGS)
auto ex::parallel_scheduler_replacement::query_parallel_scheduler_backend()
    -> std::shared_ptr<parallel_scheduler_backend> {
  return calibration_pool;
}
#endif

int main(int argc, char **argv) {
  try {
    const auto opt = parse(argc, argv);
    if (opt.workload == "erasure") {
      erasure(opt);
    } else if (opt.workload == "erasure-threaded") {
      // Keep a second thread alive so libraries with single-thread refcount
      // elision exercise the normal shared-ownership path.
      std::latch ready{1};
      std::jthread keeper([&](std::stop_token token) {
        std::mutex mutex;

        std::condition_variable_any changed;

        std::unique_lock lock(mutex);

        ready.count_down();

        changed.wait(lock, token, [] { return false; });
      });
      ready.wait();

      erasure(opt);
    } else {
      benchmark(opt);
    }
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
