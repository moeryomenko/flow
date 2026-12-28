#include "bounded-support.hpp"
#include <array>
#include <barrier>
#include <boost/ut.hpp>
#include <limits>
#include <thread>

using namespace boost::ut;
using namespace test_support;

auto finite(int &n, int end) {
  return [&n, end] {
    std::optional<int> item;
    if (n != end)
      item = n++;
    return inline_next<int>{item};
  };
}

int main() {
  "zero weight allows a full reservation and stop inside commit closes admission"_test =
      [] {
        for (bool cancel : {false, true}) {
          std::stop_source stop;
          observation out;
          int n = 0, commits = 0;
          constexpr auto big = std::numeric_limits<std::size_t>::max();
          auto s = ex::bounded_consume<int>(
              finite(n, 9), [](int &, std::size_t) { return inline_process{}; },
              ex::consumption_limits{3, big, big, 0},
              [](const int &) noexcept { return 0u; },
              [&](int &item, std::size_t index) noexcept {
                if (index != std::size_t(commits) || item != commits)
                  std::terminate();
                ++commits;
                if (cancel)
                  stop.request_stop();
              });
          auto op = ex::connect(std::move(s), sink{&out, stop.get_token()});
          ex::start(op);
          expect(out.terminals == 1 && n == commits &&
                 commits == (cancel ? 1 : 9));
          expect(cancel ? out.outcome == observation::kind::stopped
                        : out.report.peak_occupied == 1u);
        }
      };
  "two completion threads elect one driver for ordered commit"_test = [] {
    observation out;
    int n = 0;
    completion_gate a, b;
    std::array<int, 2> result{};
    std::size_t count = 0;
    auto work = [&](int &, std::size_t i) {
      return gated_process{i ? &b : &a, nullptr, true};
    };
    auto s = ex::bounded_consume<int>(
        finite(n, 2), work, ex::consumption_limits{2, 8, 4, 1},
        [](const int &) noexcept { return 4u; },
        [&](int &item, std::size_t) noexcept { result[count++] = item; });
    auto op = ex::connect(std::move(s), sink{&out, {}});
    ex::start(op);
    std::barrier start(3);
    std::jthread x([&] {
      start.arrive_and_wait();
      a.complete_one();
    });
    std::jthread y([&] {
      start.arrive_and_wait();
      b.complete_one();
    });
    start.arrive_and_wait();
    x.join();
    y.join();
    expect(count == 2u && result == std::array{0, 1});
    expect(out.terminals == 1 && out.report.completed == 2u);
  };
  "reserve before pull and release unused bytes"_test = [] {
    int n = 0;
    observation out;
    completion_gate gate;
    auto work = [&](int &, std::size_t) {
      return gated_process{&gate, nullptr};
    };
    auto s = ex::bounded_consume<int>(
        finite(n, 6), work, ex::consumption_limits{6, 10, 6},
        [](const int &) noexcept { return std::size_t{2}; });
    auto op = ex::connect(std::move(s), sink{&out, {}});
    ex::start(op);
    expect(n == 3 && gate.pending() == 3u);
    expect(gate.complete_one());
    expect(n == 4 && gate.pending() == 3u);
    while (gate.complete_one()) {
    }
    expect(out.report.completed == 6u && out.terminals == 1);
  };
  "oversize is an indexed setup error before process"_test = [] {
    observation out;
    int n = 0, calls = 0;
    auto work = [&](int &, std::size_t) {
      ++calls;
      return inline_process{};
    };
    auto s = ex::bounded_consume<int>(
        finite(n, 3), work, ex::consumption_limits{3, 8, 4},
        [](const int &) noexcept { return std::size_t{5}; });
    auto op = ex::connect(std::move(s), sink{&out, {}});
    ex::start(op);
    expect(n == 1 && calls == 0 && out.terminals == 1);
    expect(out.failure &&
           out.failure->phase == ex::consumption_phase::process_setup &&
           out.failure->index == 0u);
  };
  "ordered commit is after retirement and a gap bounds admission"_test = [] {
    for (int mode : {0, 1, 2}) {
      observation out;
      int n = 0;
      std::array<completion_gate, 4> gates;
      std::array<int, 4> values{};
      std::size_t committed = 0;
      std::atomic<int> retired{};
      std::stop_source stop;
      auto work = [&](int &item, std::size_t i) {
        item += 10;
        return gated_process{&gates[i], &retired, true};
      };
      auto commit = [&](int &item, std::size_t i) noexcept {
        if (i != committed || retired.load() < static_cast<int>(i + 1))
          std::terminate();
        values[committed++] = item;
      };
      auto s = ex::bounded_consume<int>(
          finite(n, 4), work, ex::consumption_limits{4, 16, 4, 1},
          [](const int &) noexcept { return 4u; }, commit);
      auto op = ex::connect(std::move(s), sink{&out, stop.get_token()});
      ex::start(op);
      expect(n == 2);
      expect(gates[1].complete_one());
      expect(n == 2 && committed == 0u && retired == 1);
      if (mode == 2)
        stop.request_stop();
      expect(gates[0].complete_one(mode == 1));
      if (!mode) {
        expect(committed == 2u && n == 4);
        expect(gates[3].complete_one());
        expect(gates[2].complete_one());
        expect(committed == 4u && values == std::array{10, 11, 12, 13});
        expect(out.report.completed == 4u);
      } else {
        expect(committed == 0u && n == 2);
        expect(out.outcome == (mode == 1 ? observation::kind::error
                                         : observation::kind::stopped));
      }
      expect(out.terminals == 1);
    }
  };
  "checked slots are exclusive until control destruction"_test = [] {
    int n = 0;
    observation out;
    auto make = [&](ex::consumption_storage *storage) {
      ex::consumption_limits limits{2};
      limits.storage = storage;
      return ex::bounded_consume<int>(
          finite(n, 2), [](int &, std::size_t) { return inline_process{}; },
          limits);
    };
    const auto layout = make(nullptr).slot_requirements<sink>();
    std::vector<std::byte> bytes(layout.bytes + layout.alignment);
    void *base = bytes.data();
    auto space = bytes.size();
    std::align(layout.alignment, layout.bytes, base, space);
    auto *p = static_cast<std::byte *>(base);
    ex::consumption_storage small({p, layout.bytes - 1});
    ex::consumption_storage exact({p, layout.bytes});
    expect(throws<std::length_error>(
        [&] { (void)ex::connect(make(&small), sink{&out, {}}); }));
    if (layout.alignment > 1) {
      ex::consumption_storage bad({p + 1, layout.bytes});
      expect(throws<std::length_error>(
          [&] { (void)ex::connect(make(&bad), sink{&out, {}}); }));
    }
    {
      auto op = ex::connect(make(&exact), sink{&out, {}});
      expect(exact.busy() && n == 0);
      expect(throws<std::logic_error>(
          [&] { (void)ex::connect(make(&exact), sink{&out, {}}); }));
      ex::start(op);
      expect(exact.busy() && out.terminals == 1 && n == 2);
    }
    expect(!exact.busy());
    using Op = decltype(ex::connect(make(&exact), sink{&out, {}}));
    std::optional<Op> owner;
    out.owner = &owner;
    out.destroy_owner = [](void *p) noexcept {
      static_cast<std::optional<Op> *>(p)->reset();
    };
    owner.emplace(ex::connect(make(&exact), sink{&out, {}}));
    ex::start(*owner);
    expect(!owner && !exact.busy() && out.terminals == 2);
  };
}
