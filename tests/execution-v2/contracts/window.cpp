#include <array>
#include <boost/ut.hpp>
#include <flow/detail/execution/consumption-window.hpp>
#include <numeric>
using namespace boost::ut;
namespace ex = flow::execution;
namespace d = ex::detail;

struct alignas(64) node {
  std::optional<std::size_t> index;
  node *pending{};
  static inline int live{}, fail = -1;
  node() {
    if (live == fail)
      throw std::runtime_error("slot construction");
    ++live;
  }
  ~node() { --live; }
  node(node &&) = delete;
};
int main() {
  "reject impossible reservations"_test = [] {
    for (auto x : {ex::consumption_limits{0},
                   {65537},
                   {3, 0, 1},
                   {2, 5, 0},
                   {2, 9, 10},
                   {1, 1, 1, 65536}})
      expect(throws<std::invalid_argument>(
          [&] { (void)d::consumption_budget{x}; }));
  };
  "checked arithmetic at SIZE_MAX"_test = [] {
    constexpr auto big = std::numeric_limits<std::size_t>::max();
    d::consumption_budget b({4, big, big, 0});
    auto charged = b.reserve();
    expect(!b.available(1, false));
    b.shrink(charged, 1);
    expect(!b.available(1, false));
    expect(throws<std::length_error>([&] { b.shrink(charged, 2); }));
    expect(b.used() == 1u);
    b.release(charged);
    expect(b.used() == 0u && b.available(0, true) && !b.available(1, true));
  };
  "all five-item retirement permutations commit in input order"_test = [] {
    std::array<int, 5> order{0, 1, 2, 3, 4};
    do {
      std::array<node, 5> nodes;
      d::consumption_order<node> ready;
      std::size_t next = 0;
      bool correct = true;
      for (int i : order) {
        nodes[i].index = i;
        ready.insert(nodes, nodes[i]);
        while (auto *s = ready.take(nodes)) {
          correct = correct && *s->index == next;
          ++next;
        }
      }
      expect(correct && next == 5u && !ready.take(nodes));
    } while (std::next_permutation(order.begin(), order.end()));
  };
  "partial construction rolls back the lease and exact reuse works"_test = [] {
    using bank = d::consumption_slots<node, std::allocator<node>>;
    alignas(node) std::array<std::byte, 3 * sizeof(node)> bytes;
    ex::consumption_storage storage(bytes);
    ex::consumption_limits l{3};
    l.storage = &storage;
    node::fail = 1;
    expect(throws<std::runtime_error>([&] { bank slots(l, {}); }));
    expect(node::live == 0 && !storage.busy());
    node::fail = -1;
    {
      bank slots(l, {});
      expect(storage.busy() && node::live == 3);
      expect(throws<std::logic_error>([&] { bank twice(l, {}); }));
      expect(&slots[1] != &slots[2]);
    }
    expect(!storage.busy() && node::live == 0);
  };
}
