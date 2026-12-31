// C++23 consumer of the installed P0-P2 Flow runtime on Linux.
#include <flow/cpu/adaptive.hpp>
#include <flow/runtime.hpp>

#include <array>
#include <bit>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cinttypes>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <memory>
#include <random>
#include <sched.h>
#include <semaphore>
#include <span>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace {
namespace fl = flow::graph;
namespace mem = flow::memory;
using u64 = std::uint64_t;
using clock_type = std::chrono::steady_clock;
using placement = std::array<int, 5>;
using word = std::uint32_t;
using probe_mode = flow::cpu::probe_mode;
constexpr std::size_t n = 4096;
constexpr std::size_t ids = 64;
constexpr std::uint8_t hops = 16;
constexpr std::uint8_t rounds = 4;
constexpr word terminal = std::numeric_limits<word>::max();
using packet = std::array<word, ids>;
constexpr std::size_t warmup = 32;
constexpr u64 salt = 0x9e3779b97f4a7c15ULL;

int fail(const char *message, int code = 1) {
  std::fprintf(stderr, "%s\n", message);
  return code;
}

int startup_error(flow::initialization_error error) {
  std::fprintf(stderr, "Flow startup failed (field=%d cause=%d errno=%d)\n",
               int(error.field), int(error.cause), error.native_status);
  const int e = error.native_status;
  if (error.cause == flow::initialization_failure::unsupported ||
      (error.field == flow::runtime_field::native_io &&
       (e == EPERM || e == EACCES || e == EOPNOTSUPP || e == ENOSYS)))
    return 77;
  return 1;
}

bool parse(std::string_view s, auto &value) {
  const auto end = s.data() + s.size();
  const auto result = std::from_chars(s.data(), end, value);

  return result.ec == std::errc{} && result.ptr == end;
}

bool check_placement(const placement &cpus) {
  cpu_set_t allowed{};
  if (::sched_getaffinity(0, sizeof(allowed), &allowed) ||
      CPU_COUNT(&allowed) != 5)
    return false;
  std::array<std::pair<int, int>, 5> cores{};
  for (std::size_t i = 0; i != cpus.size(); ++i) {
    if (!CPU_ISSET(cpus[i], &allowed))
      return false;
    const auto read_id = [&](const char *name, int &id) {
      char path[160];

      std::snprintf(path, sizeof(path),
                    "/sys/devices/system/cpu/cpu%d/topology/%s", cpus[i], name);

      auto *file = std::fopen(path, "r");
      if (!file)
        return false;

      const bool ok = std::fscanf(file, "%d", &id) == 1 && id >= 0;
      std::fclose(file);

      return ok;
    };
    if (!read_id("physical_package_id", cores[i].first) ||
        !read_id("core_id", cores[i].second))
      return false;
    for (std::size_t j = 0; j < i; ++j)
      if (cores[j] == cores[i])
        return false;
  }
  return true;
}

struct row {
  std::int64_t wall_ns, ts_ns, ves_ns;
  unsigned retries;
  int cpu;
  probe_mode selected;
  u64 ts, ves;
  std::int64_t cycle_ns;
};

struct experiment {
  u64 seed{};
  std::string_view phase, mode;
  flow::runtime_fixed_cpu_profile profile{};
  flow::cpu::probe_policy policy{};
};

u64 checksum(const packet &values) noexcept {
  u64 digest{};
  for (auto v : values)
    digest = std::rotl(digest + v, 13) ^ salt;

  return digest;
}

// Queue one graph at a time. The owner retains leases, callbacks, semaphore
// and backing through join. The control node is a successor of VES only.
struct trial {
  alignas(64) std::array<word, n> table{};
  alignas(64) packet output{};
  alignas(64) packet starts{};
  alignas(64) std::array<word, n> task_input{};
  alignas(64) u64 task_value{};
  int task_cpu{-1};
  clock_type::time_point task_end{};
  alignas(64) clock_type::time_point vector_end{};
  alignas(64) std::binary_semaphore done{0};
  bool valid{};
  u64 expected_ts{};
  packet initial[2]{}, expected[2]{};

  bool prepare(u64 seed) {
    std::mt19937_64 random(seed);
    // Dense chains stay in [0,n-1). A load from n-1 terminates immediately.
    for (auto &entry : table)
      entry = static_cast<word>(random() % (n - 1));

    table.back() = terminal;

    for (auto &value : task_input) {
      value = static_cast<word>(random());
      expected_ts = std::rotl(expected_ts + value, 13) ^ salt;
    }

    for (std::size_t i = 0; i < ids; ++i) {
      initial[0][i] = static_cast<word>(random() % (n - 1));

      initial[1][i] = i % 8 == 7 ? initial[0][i] : static_cast<word>(n - 1);
      for (unsigned phase = 0; phase < 2; ++phase) {
        word p = initial[phase][i];
        for (unsigned j = 0; j < hops && p < n; ++j)
          p = table[p];

        expected[phase][i] = p < n ? p : terminal;
      }
    }

    u64 inverse = expected_ts;
    for (auto it = task_input.rbegin(); it != task_input.rend(); ++it)
      inverse = std::rotr(inverse ^ salt, 13) - *it;

    return inverse == 0;
  }

  static fl::outcome task(void *p, fl::node_id id,
                          const fl::stage &stage) noexcept {
    auto &self = *static_cast<trial *>(p);

    const auto input = stage.bytes(0);
    if (id != 0 || !input || input->size() != sizeof(self.task_input) ||
        input->data() != std::as_bytes(std::span{self.task_input}).data())
      return fl::outcome::failed;

    u64 value{};
    for (auto word : self.task_input)
      value = std::rotl(value + word, 13) ^ salt;

    self.task_value = value;
    self.task_cpu = ::sched_getcpu();
    self.task_end = clock_type::now();

    return fl::outcome::success;
  }

  static fl::outcome mark(void *p, fl::node_id id, const fl::stage &) noexcept {
    // Includes VES retirement and owner scheduling up to this control callback.
    static_cast<trial *>(p)->vector_end = clock_type::now();
    return id == 2 ? fl::outcome::success : fl::outcome::failed;
  }

  static void finish(void *p, flow::runtime_flow_result result) noexcept {
    auto &self = *static_cast<trial *>(p);

    self.valid = result.nodes.size() == 3 &&
                 result.nodes[0].outcome == fl::outcome::success &&
                 result.nodes[1].outcome == fl::outcome::success &&
                 result.nodes[2].outcome == fl::outcome::success;
    self.done.release();
  }
};

struct units {
  mem::unit_slot table, output, starts, other;
  std::array<mem::lease, 4> leases{};

  explicit units(mem::root_account &root)
      : table(root), output(root), starts(root), other(root) {}
};

// The bounded trace can fill before a delayed TS is dispatched. Drain on
// the producer during warmup, keeping only evidence from this one graph.
// Always acquire completion before reporting any error or reusing storage.
struct charge_witness {
  u64 offer{};
  bool seen_ts{}, seen_ves{}, same = true;
  const char *error{};

  void drain(flow::runtime &rt, const flow::runtime_task_stage &ts,
             probe_mode selected) {
    std::array<flow::runtime_trace_event, flow::runtime_trace_capacity> trace{};
    const auto count = rt.drain_trace(flow::runtime_trace_lane::cpu, trace);

    const auto charge = selected == probe_mode::fixed
                            ? flow::runtime_cpu_charge{40, 2, 32, 0}
                            : flow::runtime_cpu_charge{104, 32, 32, 0};

    for (const auto &event : std::span{trace}.first(count)) {
      if (event.transition != flow::runtime_transition::dispatched)
        continue;

      if (!seen_ts && !seen_ves)
        offer = event.offer;

      same = same && offer == event.offer;

      if (event.node == 0) {
        if (event.task_charge_kind != ts.charge_kind ||
            event.cpu_charge != ts.charge)
          error = "TS charge mismatch";

        seen_ts = true;
      } else if (event.node == 1) {
        if (event.task_charge_kind || event.cpu_charge != charge)
          error = "VES charge mismatch";

        seen_ves = true;
      } else {
        error = "unexpected CPU dispatch";
      }
    }
  }
};

int measure(flow::runtime &rt, mem::root_account &root, units &storage,
            trial &work, const placement &cpus, const experiment &config,
            std::span<row> samples) {
  const auto certs =
      flow::cpu::register_probe_pair(rt.vector_scheduler(), hops, rounds);
  if (!certs)
    return fail("probe pair registration failed",
                certs.error() == flow::cpu::kernel_error::unsupported ? 77 : 1);

  flow::cpu::probe_selector selector{ids, hops, config.policy};

  const auto reserve = [](mem::unit_slot &slot, auto &buffer) {
    auto bytes = std::as_writable_bytes(std::span{buffer});
    return mem::reserve_request{&slot, bytes, bytes.size(), 64};
  };
  const std::array requests{reserve(storage.table, work.table),
                            reserve(storage.output, work.output),
                            reserve(storage.starts, work.starts),
                            reserve(storage.other, work.task_input)};

  std::array<mem::reservation, 4> reservations{};
  if (!root.try_reserve(requests, reservations))
    return fail("memory reservation failed");

  auto &leases = storage.leases;

  for (std::size_t i = 0; i != leases.size(); ++i)
    leases[i] = reservations[i].materialize();

  const std::array bindings{fl::binding{&leases[0], leases[0].identity()},
                            fl::binding{&leases[1], leases[1].identity()},
                            fl::binding{&leases[2], leases[2].identity()},
                            fl::binding{&leases[3], leases[3].identity()}};

  using enum mem::access_mode;

  const std::array vector_ranges{
      fl::access{0, 0, sizeof(work.table), read_only},
      fl::access{1, 0, sizeof(work.output), read_write},
      fl::access{2, 0, sizeof(work.starts), read_only}};

  const std::array task_ranges{
      fl::access{3, 0, sizeof(work.task_input), read_only}};

  constexpr fl::route cpu{fl::domain::cpu, 0, 0};

  constexpr fl::route control{fl::domain::control, 0, 0};
  const std::array nodes{fl::node{cpu, task_ranges},
                         fl::node{cpu, vector_ranges}, fl::node{control, {}}};

  constexpr std::array edges{fl::edge{1, 2, fl::dependency::require_success}};
  const fl::description plan{nodes, edges, bindings, {}};

  const flow::runtime_task_stage ts{
      &work, trial::task, flow::runtime_charge_kind::declared, {257, 1, 0, 0}};

  const flow::runtime_flow_completion completion{&work, trial::finish};

  const bool adaptive = config.mode == "adaptive";

  const auto abort_run = [&](const char *why) {
    selector.reset();
    return fail(why);
  };

  unsigned verified_modes{};
  for (std::size_t i = 0; i != samples.size(); ++i) {
    const auto cycle_start = clock_type::now();

    bool sparse =
        config.phase == "sparse" || (config.phase == "phased" && i >= warmup &&
                                     ((i - warmup) / 256) % 2 == 1);
    if (config.phase == "shifted" && i >= warmup) {
      const auto x = (i - warmup + config.seed % 512) % 512;
      sparse = (37 <= x && x < 186) || x >= 269;
    }
    // The controller sees only previously validated timings. Preserve history
    // across the warmup boundary and phase changes. Freeze before any retries.
    const auto selected =
        adaptive
            ? selector.current()
            : (config.mode == "fixed" ? probe_mode::fixed : probe_mode::refill);
    const std::array<flow::runtime_stage, 3> stages{
        ts, flow::runtime_vector_stage{certs->select(selected), 0, 1, 2, {}},
        flow::runtime_task_stage{&work, trial::mark}};

    work.starts = work.initial[sparse];
    const auto &expected = work.expected[sparse];

    for (std::size_t id = 0; id < ids; ++id)
      work.output[id] = ~expected[id];

    work.valid = false;
    work.task_cpu = -1;
    work.task_value = ~work.expected_ts;
    work.task_end = work.vector_end = {};

    unsigned retries{};

    const auto begin = clock_type::now();
    for (;;) {
      const auto accepted = rt.try_submit(plan, stages, {}, completion);
      if (accepted)
        break;
      if (accepted.error() != fl::flow_error::contended &&
          accepted.error() != fl::flow_error::frontier_exhausted) {
        std::fprintf(stderr, "try_submit failed (error=%d)\n",
                     int(accepted.error()));
        return abort_run("fatal submission failure");
      }
      if (++retries > 100000 ||
          clock_type::now() - begin > std::chrono::seconds(2))
        return abort_run("submission retry limit reached");

      std::this_thread::yield();
    }

    charge_witness witness{};

    if (i < warmup) {
      while (!work.done.try_acquire()) {
        witness.drain(rt, ts, selected);

        if (witness.seen_ts && witness.seen_ves) {
          work.done.acquire();
          break;
        }

        std::this_thread::yield();
      }
    } else {
      work.done.acquire();
    }

    const auto end = clock_type::now();

    if (i < warmup) {
      witness.drain(rt, ts, selected);

      if (witness.error)
        return abort_run(witness.error);
    }

    if (!work.valid || work.task_end <= begin || work.vector_end <= begin ||
        work.task_end > end || work.vector_end > end ||
        (work.task_cpu != cpus[0] && work.task_cpu != cpus[1]) ||
        work.task_value != work.expected_ts || work.output != expected)
      return abort_run("invalid completion, placement, timing or result");

    const auto elapsed = [begin](clock_type::time_point point) {
      return std::chrono::duration_cast<std::chrono::nanoseconds>(point - begin)
          .count();
    };
    const auto wall = elapsed(end);

    const auto task = elapsed(work.task_end);

    const auto vector = elapsed(work.vector_end);
    if (task <= 0 || vector <= 0)
      return abort_run("insufficient clock precision");
    if (adaptive &&
        !selector.observe(static_cast<u64>(wall), static_cast<u64>(task)))
      return abort_run("invalid probe selector observation");

    if (i < warmup) {
      samples[i].selected = selected;
      samples[i].wall_ns = wall;
      samples[i].ts_ns = task;

      const bool fixed = selected == probe_mode::fixed;
      if (witness.seen_ts && witness.seen_ves && witness.same)
        verified_modes |= fixed ? 1U : 2U;

      if (i + 1 == warmup) {
        const auto required = adaptive ? 3U : (fixed ? 1U : 2U);
        if (verified_modes != required) {
          std::fprintf(stderr, "warmup witnesses=%u required=%u\n",
                       verified_modes, required);
          return abort_run("insufficient warmup charge evidence");
        }
      }
    } else {
      samples[i] = {wall,
                    task,
                    vector,
                    retries,
                    work.task_cpu,
                    selected,
                    work.task_value,
                    checksum(work.output),
                    0};
      // Charge the controller and the scalar result check to the producer.
      samples[i].cycle_ns =
          std::chrono::duration_cast<std::chrono::nanoseconds>(
              clock_type::now() - cycle_start)
              .count();
    }
  }
  std::fprintf(stderr, "P2 charge witnesses=%u\n", verified_modes);
  return 0;
}

int run(const placement &cpus, const experiment &options,
        std::span<row> samples) {
  trial work;
  if (!work.prepare(options.seed))
    return fail("invalid checksum reference");

  mem::root_account root;

  mem::reclamation_domain reclamation;

  flow::runtime_control control;

  const std::array workers{cpus[0], cpus[1]};
  flow::runtime_config config{
      .agent_mode = flow::runtime_agent_mode::runtime_owned,
      .cpu = workers[0],
      .authorized_threads = 4,
      .storage = {.account = &root, .reclamation = &reclamation},
      .control = &control,
      .cpu_policy = flow::runtime_cpu_policy::one_worker_per_core,
      .allowed_worker_cpus = workers,
      .io_cpu = cpus[2],
      .retirement_cpu = cpus[3]};

  const auto profile = options.profile;

  const auto layout = flow::runtime_requirements_fixed_cpu(config, profile);
  if (!layout)
    return startup_error(layout.error());
  if (layout->threads != 4 || layout->eligible_worker_cpus != 2)
    return fail("unexpected runtime placement");

  void *allocation{};
  if (::posix_memalign(&allocation, layout->alignment, layout->bytes))
    return fail("runtime allocation failed");

  const std::unique_ptr<void, decltype(&std::free)> backing{allocation,
                                                            &std::free};
  config.backing = {static_cast<std::byte *>(allocation), layout->bytes};

  if (!root.configure(2 * (n + ids) * sizeof(word), 64, 4) ||
      !reclamation.start({0, 1}))
    return fail("runtime memory setup failed");

  int result{};
  {
    units storage{root};

    auto owner = flow::make_runtime_fixed_cpu(config, profile);
    if (!owner) {
      result = startup_error(owner.error());
    } else {
      cpu_set_t pin{}, actual{};
      CPU_SET(cpus[4], &pin);
      if (::sched_setaffinity(0, sizeof(pin), &pin) ||
          ::sched_getaffinity(0, sizeof(actual), &actual) ||
          !CPU_EQUAL(&pin, &actual))
        result = fail("submitter affinity unavailable", 77);
      else
        result = measure(**owner, root, storage, work, cpus, options, samples);
      (*owner)->request_shutdown(flow::shutdown_mode::drain);
      if ((*owner)->join() != flow::runtime_join::joined)
        return fail("join failed");
    }
  }
  if (!reclamation.finish() || !control.idle())
    return fail("runtime control or reclamation still active");

  return result;
}
} // namespace

int main(int argc, char **argv) {
  placement cpus{};

  std::size_t count{};

  experiment options{};

  u64 scale{};

  if (argc != 20)
    return fail("usage: probe A B IO RET PRODUCER SAMPLES SEED PHASE MODE "
                "READ WRITE IRREGULAR PREFETCH BURST_SCALE "
                "ENTRY_PCT EXIT_PCT MIN_WINS DWELL TS_GUARD_PCT",
                2);
  for (std::size_t i = 0; i != cpus.size(); ++i)
    if (!parse(argv[i + 1], cpus[i]) || cpus[i] < 0 || cpus[i] >= CPU_SETSIZE)
      return fail("invalid CPU ID", 2);
  options.phase = argv[8];
  options.mode = argv[9];

  auto &rate = options.profile.rate;

  if (!parse(argv[6], count) || !count || count > 1'000'000 ||
      !parse(argv[7], options.seed) ||
      (options.phase != "dense" && options.phase != "sparse" &&
       options.phase != "phased" && options.phase != "shifted") ||
      (options.mode != "fixed" && options.mode != "refill" &&
       options.mode != "adaptive") ||
      !parse(argv[10], rate.read_lines) || !rate.read_lines ||
      !parse(argv[11], rate.write_work) || !rate.write_work ||
      !parse(argv[12], rate.irregular_accesses) || !rate.irregular_accesses ||
      !parse(argv[13], rate.prefetch_requests) || !rate.prefetch_requests ||
      !parse(argv[14], scale) || scale == 0 || scale > 16)
    return fail("invalid count, seed, phase, mode, rate or burst scale", 2);

  auto &policy = options.policy;

  if (!parse(argv[15], policy.entry_pct) || !parse(argv[16], policy.exit_pct) ||
      !parse(argv[17], policy.min_wins) || !parse(argv[18], policy.dwell) ||
      !parse(argv[19], policy.ts_guard_pct) || !policy.valid())
    return fail("invalid probe policy", 2);

  options.profile.burst = {514 * scale, 257 * scale, 64 * scale, 64 * scale};

  if (!check_placement(cpus))
    return fail("need exactly five allowed, distinct physical cores", 77);

  std::vector<row> samples(warmup + count);
  if (const int error = run(cpus, options, samples))
    return error;
  std::fprintf(stderr, "P2 policy=%u,%u,%u,%u,%u\n", policy.entry_pct,
               policy.exit_pct, policy.min_wins, policy.dwell,
               policy.ts_guard_pct);
  std::fprintf(stderr,
               "P2 budget=%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64
               ",%" PRIu64 "\n",
               rate.read_lines, rate.write_work, rate.irregular_accesses,
               rate.prefetch_requests, scale);
  if (options.mode == "adaptive") {
    for (std::size_t i = 0; i != warmup; ++i) {
      const auto &s = samples[i];
      std::fprintf(stderr, "P2 warmup=%zu,%s,%" PRId64 ",%" PRId64 "\n", i,
                   s.selected == probe_mode::fixed ? "fixed" : "refill",
                   s.wall_ns, s.ts_ns);
    }
  }
  std::puts("sample,wall_ns,ts_ns,ves_ns,retries,ts_cpu,selected,ts_value,"
            "ves_value,cycle_ns");
  for (std::size_t i = 0; i != count; ++i) {
    const auto &s = samples[warmup + i];
    std::printf("%zu,%" PRId64 ",%" PRId64 ",%" PRId64 ",%u,%d,%s,%" PRIu64
                ",%" PRIu64 ",%" PRId64 "\n",
                i, s.wall_ns, s.ts_ns, s.ves_ns, s.retries, s.cpu,
                s.selected == probe_mode::fixed ? "fixed" : "refill", s.ts,
                s.ves, s.cycle_ns);
  }
  return std::fflush(stdout) != 0 || std::ferror(stdout);
}
