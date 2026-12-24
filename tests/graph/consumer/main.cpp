#include <flow/graph.hpp>

#include <array>
#include <cstdlib>

#if defined(__cpp_exceptions) || defined(_CPPUNWIND)
#error The installed consumer must be built without exceptions
#endif

int main() {
  namespace graph = ::flow::graph;

  namespace memory = ::flow::memory;

  memory::root_account root;
  if (!root.configure(8, 1, 1)) {
    return 1;
  }

  auto const routes = std::array{graph::route{graph::domain::cpu, 1, 1},
                                 graph::route{graph::domain::io, 1, 2}};
  graph::root_gate gate{root, routes, {1, 2, 1, 2, 1}};

  std::array<graph::node_slot, 2> node_slots{};

  std::array<graph::access_slot, 2> access_slots{};

  std::array<graph::edge, 1> edge_slots{};

  std::array<memory::lease, 1> leases{};

  std::array<memory::reservation, 1> promises{};

  std::array<std::uint8_t, 4> scratch{};

  graph::flow_slot slot{
      gate, {node_slots, access_slots, edge_slots, leases, promises}};

  std::array<std::byte, 8> bytes{};

  memory::unit_slot unit{root};
  auto const future =
      std::array{memory::reserve_request{&unit, bytes, bytes.size()}};
  auto const write = std::array{
      graph::access{0, 0, bytes.size(), memory::access_mode::read_write}};
  auto const read = std::array{
      graph::access{0, 0, bytes.size(), memory::access_mode::read_only}};
  auto const nodes =
      std::array{graph::node{routes[0], write}, graph::node{routes[1], read}};

  auto const edges = std::array{graph::edge{0, 1}};

  auto active = gate.try_accept(slot, {nodes, edges, {}, future}, scratch);
  if (!active) {
    return 2;
  }

  gate.seal_roots();

  auto producer = gate.try_start(*active, 0);
  if (!producer) {
    std::abort();
  }

  producer->writable_bytes(0)->front() = std::byte{1};
  producer->finish(graph::outcome::success);

  auto consumer = gate.try_start(*active, 1);
  if (!consumer || consumer->bytes(0)->front() != std::byte{1}) {
    std::abort();
  }

  consumer->finish(graph::outcome::success);

  return gate.try_retire(*active) && unit.idle() ? 0 : 3;
}
