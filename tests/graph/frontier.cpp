#include <flow/graph.hpp>

#include <boost/ut.hpp>

#include <array>
#include <barrier>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <new>
#include <source_location>
#include <thread>
#include <utility>

namespace {

thread_local bool forbid_allocations = false;
}

void *operator new(std::size_t size) {
  if (!forbid_allocations) {
    if (void *address = std::malloc(size == 0 ? 1 : size); address != nullptr) {
      return address;
    }
  }

  std::abort();
}

void *operator new[](std::size_t size) { return ::operator new(size); }
void operator delete(void *address) noexcept { std::free(address); }
void operator delete[](void *address) noexcept { ::operator delete(address); }
void operator delete(void *address, std::size_t) noexcept {
  ::operator delete(address);
}

void operator delete[](void *address, std::size_t) noexcept {
  ::operator delete[](address);
}

namespace {
namespace graph = ::flow::graph;
namespace memory = ::flow::memory;
using enum graph::flow_error;
using enum memory::access_mode;

void check(bool condition, std::source_location const source =
                               std::source_location::current()) {
  if (!condition) {
    std::fprintf(stderr, "%s:%u: check failed\n", source.file_name(),
                 source.line());
    std::abort();
  }
}

void verify(bool condition, std::source_location const source =
                                std::source_location::current()) {
  boost::ut::expect(condition);
  check(condition, source);
}

template <class Result>
auto failed_with(Result const &result, graph::flow_error error) -> bool {
  return !result && result.error() == error;
}

constexpr auto cpu = graph::route{graph::domain::cpu, 7, 1};
constexpr auto io = graph::route{graph::domain::io, 7, 2};
constexpr auto routes = std::array{cpu, io};

struct fixture {
  memory::root_account root;
  graph::root_gate gate{root, routes, {2, 4, 4, 4, 4}};
  memory::unit_slot input{root};
  memory::unit_slot output{root};
  std::array<std::byte, 8> bytes{};
  std::array<std::byte, 8> future{};

  fixture() { check(root.configure(16, 1, 4).has_value()); }

  auto reserve_input() -> memory::lease {
    auto const request = memory::reserve_request{&input, bytes, bytes.size()};
    memory::reservation reserved;
    check(root.try_reserve(std::span{&request, 1}, std::span{&reserved, 1})
              .has_value());
    return reserved.materialize();
  }
};

struct storage {
  std::array<graph::node_slot, 4> nodes{};
  std::array<graph::access_slot, 4> accesses{};
  std::array<graph::edge, 4> edges{};
  std::array<memory::lease, 4> leases{};
  std::array<memory::reservation, 4> promises{};
  std::array<std::uint8_t, 16> scratch{};
  graph::flow_slot slot;

  explicit storage(graph::root_gate &gate)
      : slot(gate, {nodes, accesses, edges, leases, promises}) {}

  auto accept(graph::root_gate &gate, graph::description const &plan) {
    return gate.try_accept(slot, plan, scratch);
  }
};

void validation_and_reuse() {
  std::array<bool, 32> checks{};
  std::size_t count = 0;
  const auto probe = [&](bool condition, std::source_location const source =
                                             std::source_location::current()) {
    check(count < checks.size(), source);
    checks[count++] = condition;
    check(condition, source);
  };
  forbid_allocations = true;
  fixture f;
  storage records{f.gate};
  auto input = f.reserve_input();
  auto const old_identity = input.identity();
  input.reset();
  input = f.reserve_input();
  auto const read_lease = input.slice(0, 4, read_only);
  probe(read_lease.has_value());

  auto binding = std::array{graph::binding{&*read_lease, old_identity},
                            graph::binding{&input, input.identity()}};
  auto read =
      std::array{graph::access{0, 0, 4, memory::access_mode::read_only}};
  auto write = std::array{graph::access{1, 2, 1, read_write}};
  auto const nodes = std::array{graph::node{cpu, read}, graph::node{io, write}};
  auto const direct = std::array{graph::edge{0, 1}};
  auto plan = graph::description{nodes, direct, binding, {}};
  probe(failed_with(records.accept(f.gate, plan), invalid_binding));
  binding[0].identity = read_lease->identity();
  read[0].length = std::numeric_limits<std::size_t>::max();
  probe(failed_with(records.accept(f.gate, plan), invalid_range));
  read[0].length = 4;
  read[0].mode = read_write;
  probe(failed_with(records.accept(f.gate, plan), access_denied));
  read[0].mode = memory::access_mode::read_only;
  plan.edges = {};
  probe(failed_with(records.accept(f.gate, plan), conflicting_access));
  auto const cycle = std::array{graph::edge{0, 1}, graph::edge{1, 0}};
  plan.edges = cycle;
  probe(failed_with(records.accept(f.gate, plan), cyclic_dependency));

  auto const self = std::array{graph::edge{0, 1}, graph::edge{0, 0}};
  plan.edges = self;
  probe(failed_with(records.accept(f.gate, plan), cyclic_dependency));

  plan.edges = direct;
  auto accepted = records.accept(f.gate, plan);
  probe(accepted.has_value());
  probe(failed_with(f.gate.try_start(*accepted, 2), frontier_exhausted));
  probe(failed_with(f.gate.try_start(*accepted, 1), not_ready));
  auto first = f.gate.try_start(*accepted, 0);
  probe(first.has_value());
  probe(failed_with(first->bytes(1), invalid_range));
  first->finish(graph::outcome::success);
  auto second = f.gate.try_start(*accepted, 1);
  probe(second.has_value());
  second->finish(graph::outcome::success);
  probe(f.gate.try_retire(*accepted).has_value());
  auto next = records.accept(f.gate, plan);
  probe(next.has_value());
  probe(failed_with(f.gate.try_start(*accepted, 0), invalid_flow));
  probe(f.gate.try_cancel(*next).has_value());
  probe(failed_with(f.gate.try_start(*next, 0), skipped));
  probe(failed_with(f.gate.try_start(*next, 1), skipped));
  probe(f.gate.try_retire(*next).has_value());
  forbid_allocations = false;

  for (std::size_t index = 0; index < count; ++index)
    boost::ut::expect(checks[index]);
}

void sealed_descendants_publish_and_keep_storage() {
  fixture f;
  storage records{f.gate};
  storage other{f.gate};
  auto input = f.reserve_input();
  auto const binding = std::array{graph::binding{&input, input.identity()}};
  auto const future =
      std::array{memory::reserve_request{&f.output, f.future, f.future.size()}};
  auto const producer = std::array{graph::access{0, 0, 4, read_write},
                                   graph::access{1, 0, 8, read_write}};
  auto const consumer = std::array{graph::access{1, 0, 8, read_only}};
  auto const nodes =
      std::array{graph::node{cpu, producer}, graph::node{io, consumer}};
  auto const edges = std::array{graph::edge{0, 1}};
  auto const plan = graph::description{nodes, edges, binding, future};
  verify(f.root.try_set_cap(15).has_value());
  verify(failed_with(records.accept(f.gate, plan), capacity_exhausted));
  verify(f.root.try_usage()->reserved == 0 && f.output.idle());
  verify(f.root.try_set_cap(16).has_value());
  auto accepted = records.accept(f.gate, plan);
  verify(accepted.has_value());
  verify(f.root.try_usage()->reserved == 8);
  input.reset();
  verify(!f.input.idle());
  auto const fresh = graph::description{nodes, edges, {}, {}};
  f.gate.seal_roots();
  verify(failed_with(other.accept(f.gate, fresh), roots_sealed));

  auto start = f.gate.try_start(*accepted, 0);
  verify(start.has_value() && start->target() == cpu);
  verify(f.root.try_usage()->reserved == 0 &&
         f.root.try_usage()->retained == 16);
  verify(failed_with(f.gate.try_retire(*accepted), not_ready));
  verify(failed_with(f.gate.try_start(*accepted, 0), already_started));
  bool worker_bytes_valid = false;
  std::jthread worker(
      [task = std::move(*start), &worker_bytes_valid]() mutable {
        forbid_allocations = true;
        auto bytes = task.writable_bytes(1);
        worker_bytes_valid = bytes && bytes->size() == 8;
        check(worker_bytes_valid);
        (*bytes)[3] = std::byte{42};
        task.finish(graph::outcome::success);
      });
  for (;;) {
    auto next = f.gate.try_start(*accepted, 1);
    if (failed_with(next, not_ready)) {
      std::this_thread::yield();
      continue;
    }
    verify(next.has_value() && next->target() == io);
    verify(failed_with(next->writable_bytes(0), access_denied));
    verify(next->bytes(0)->data()[3] == std::byte{42});
    verify(next->identity(0)->owner == &f.output);
    next->finish(graph::outcome::success);
    break;
  }
  worker.join();
  verify(worker_bytes_valid);
  memory::lease result;
  std::array<memory::lease, 2> invalid_results{};
  verify(failed_with(f.gate.try_retire(*accepted, invalid_results),
                     invalid_storage));
  verify(!f.input.idle() && !f.output.idle());
  verify(f.gate.try_retire(*accepted, std::span{&result, 1}).has_value());
  verify(f.input.idle() && !f.output.idle());
  verify(result.bytes()[3] == std::byte{42});
  result.reset();
  verify(f.output.idle());
}

void sharing_and_transitive_failure() {
  fixture f;
  auto input = f.reserve_input();
  storage records{f.gate};
  storage second{f.gate};
  storage third{f.gate};
  auto const binding = std::array{graph::binding{&input, input.identity()}};
  auto const read = std::array{graph::access{0, 0, 4, read_only}};
  auto const disjoint = std::array{graph::access{0, 4, 4, read_write}};
  auto const can_share = std::array{
      graph::node{cpu, read}, graph::node{io, disjoint}, graph::node{io, read}};
  auto const sharing_plan = graph::description{can_share, {}, binding, {}};
  auto const unrelated_reader = std::array{graph::node{cpu, read}};
  auto const other_plan = graph::description{unrelated_reader, {}, binding, {}};
  auto const sharing = records.accept(f.gate, sharing_plan);
  auto const other = second.accept(f.gate, other_plan);
  verify(sharing && other);
  verify(failed_with(third.accept(f.gate, other_plan), frontier_exhausted));

  for (std::size_t id = 0; id < can_share.size(); ++id) {
    auto active = f.gate.try_start(*sharing, id);
    verify(active.has_value());
    active->finish(graph::outcome::success);
  }

  auto shared_reader = f.gate.try_start(*other, 0);
  verify(shared_reader.has_value());
  shared_reader->finish(graph::outcome::success);
  verify(f.gate.try_retire(*sharing).has_value());
  verify(f.gate.try_retire(*other).has_value());

  auto const write = std::array{graph::access{0, 0, 8, read_write}};
  auto const ordered = std::array{graph::node{cpu, write}, graph::node{io, {}},
                                  graph::node{io, read}};
  auto const edges = std::array{graph::edge{0, 1}, graph::edge{1, 2}};
  auto const order_plan = graph::description{ordered, edges, binding, {}};
  verify(failed_with(f.gate.try_accept(records.slot, order_plan,
                                       std::span{records.scratch}.first(8)),
                     invalid_storage));
  auto const accepted = records.accept(f.gate, order_plan);
  verify(accepted.has_value());
  auto producer = f.gate.try_start(*accepted, 0);
  verify(producer.has_value());
  producer->finish(graph::outcome::failed);
  verify(failed_with(f.gate.try_start(*accepted, 2), not_ready));
  verify(failed_with(f.gate.try_start(*accepted, 1), skipped));
  verify(failed_with(f.gate.try_start(*accepted, 2), skipped));
  verify(f.gate.try_retire(*accepted).has_value());

  // A fan-out orders the source with both targets, but not the targets
  // with each other, even when their IDs straddle the source.
  auto const fan = std::array{graph::edge{1, 0}, graph::edge{1, 2}};
  verify(failed_with(records.accept(f.gate, {ordered, fan, binding, {}}),
                     conflicting_access));

  // The write and read must also be ordered for reverse and mixed node IDs.
  for (auto const &path : {std::array{graph::edge{2, 1}, graph::edge{1, 0}},
                           std::array{graph::edge{1, 2}, graph::edge{2, 0}}}) {
    auto const order =
        std::array{path[0].predecessor, path[0].successor, path[1].successor};
    auto nodes = ordered;
    for (std::size_t i = 0; i < order.size(); ++i)
      nodes[order[i]] = ordered[i];

    auto const handle = records.accept(f.gate, {nodes, path, binding, {}});
    verify(handle.has_value());

    for (auto id : order) {
      auto stage = f.gate.try_start(*handle, id);
      verify(stage.has_value());
      stage->finish(graph::outcome::success);
    }

    verify(f.gate.try_retire(*handle).has_value());
  }

  auto const unauthorized =
      std::array{graph::node{graph::route{graph::domain::cpu, 8, 1}, {}}};
  verify(failed_with(records.accept(f.gate, {unauthorized, {}, {}, {}}),
                     unauthorized_route));
}

void skip_and_cleanup_release() {
  fixture f;
  storage records{f.gate};
  auto const future =
      std::array{memory::reserve_request{&f.output, f.future, f.future.size()}};
  auto const write = std::array{graph::access{0, 0, 8, read_write}};
  auto const nodes =
      std::array{graph::node{cpu, {}}, graph::node{io, write},
                 graph::node{io, {}, graph::stage_kind::cleanup}};
  auto const edges = std::array{
      graph::edge{0, 1}, graph::edge{1, 2, graph::dependency::after_terminal}};
  auto accepted =
      records.accept(f.gate, graph::description{nodes, edges, {}, future});
  verify(accepted.has_value());
  f.gate.seal_roots();
  {
    auto running = f.gate.try_start(*accepted, 0);
    verify(running.has_value());
    verify(!running->stop_requested());
    verify(f.gate.try_cancel(*accepted).has_value());
    verify(running->stop_requested());
    verify(failed_with(f.gate.try_start(*accepted, 1), not_ready));
    // Dropping the started right publishes stopped.
  }
  verify(failed_with(f.gate.try_start(*accepted, 1), skipped));
  verify(f.root.try_usage()->reserved == 8);
  auto cleanup = f.gate.try_start(*accepted, 2);
  verify(cleanup.has_value());
  cleanup->finish(graph::outcome::success);
  verify(f.gate.try_retire(*accepted).has_value());
  verify(f.root.try_usage()->reserved == 0 && f.output.idle());
}

void concurrent_roots_cannot_own_conflicting_writes() {
  fixture f;
  storage first{f.gate};
  storage second{f.gate};
  auto input = f.reserve_input();
  auto const binding = std::array{graph::binding{&input, input.identity()}};
  auto const write = std::array{graph::access{0, 0, 8, read_write}};
  auto const nodes = std::array{graph::node{cpu, write}};
  auto const plan = graph::description{nodes, {}, binding, {}};
  std::barrier start{2};
  std::expected<graph::flow_handle, graph::flow_error> a;
  std::expected<graph::flow_handle, graph::flow_error> b;
  {
    std::jthread worker([&] {
      start.arrive_and_wait();
      a = first.accept(f.gate, plan);
    });
    start.arrive_and_wait();
    b = second.accept(f.gate, plan);
  }
  verify(a.has_value() != b.has_value());
  auto const &rejected = a ? b : a;
  verify(rejected.error() == contended ||
         rejected.error() == conflicting_access);
  auto sequential = (a ? second : first).accept(f.gate, plan);
  verify(failed_with(sequential, conflicting_access));
  auto const accepted = a ? *a : *b;
  auto stage = f.gate.try_start(accepted, 0);
  verify(stage.has_value());
  stage->finish(graph::outcome::success);
  verify(f.gate.try_retire(accepted).has_value());
}

void seal_races_with_root_publication() {
  fixture f;
  storage accepted_slot{f.gate};
  storage later_slot{f.gate};
  auto const nodes = std::array{graph::node{cpu, {}}, graph::node{io, {}}};
  auto const edges = std::array{graph::edge{0, 1}};
  auto const plan = graph::description{nodes, edges, {}, {}};
  std::barrier start{2};
  std::expected<graph::flow_handle, graph::flow_error> accepted;
  {
    std::jthread racing([&] {
      start.arrive_and_wait();
      accepted = accepted_slot.accept(f.gate, plan);
    });
    start.arrive_and_wait();
    f.gate.seal_roots();
  }
  verify(failed_with(later_slot.accept(f.gate, plan), roots_sealed));
  if (!accepted) {
    verify(accepted.error() == roots_sealed);
    return;
  }

  auto root = f.gate.try_start(*accepted, 0);
  verify(root.has_value());
  verify(failed_with(f.gate.try_start(*accepted, 1), not_ready));
  root->finish(graph::outcome::success);
  auto descendant = f.gate.try_start(*accepted, 1);
  verify(descendant.has_value());
  descendant->finish(graph::outcome::success);
  verify(f.gate.try_retire(*accepted).has_value());
}

} // namespace

int main(int argc, const char **argv) {
  using namespace boost::ut;
  [[maybe_unused]] suite frontier = [] {
    "frontier/allocation-free validation and reuse"_test = [] {
      validation_and_reuse();
    };

    "frontier/sealed descendants publish and retain storage"_test =
        sealed_descendants_publish_and_keep_storage;
    "frontier/sharing and transitive failure"_test =
        sharing_and_transitive_failure;
    "frontier/cancel skips work and releases cleanup"_test =
        skip_and_cleanup_release;
    "frontier/concurrent conflicting writes"_test =
        concurrent_roots_cannot_own_conflicting_writes;
    "frontier/seal races with root publication"_test = [] {
      for (int attempt = 0; attempt < 64; ++attempt)
        seal_races_with_root_publication();
    };
  };

  return cfg<override>.run({.argc = argc, .argv = argv});
}
