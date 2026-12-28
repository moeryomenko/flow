#include "bounded-support.hpp"
#include <array>
#include <barrier>
#include <boost/ut.hpp>
#include <thread>

using namespace boost::ut;
using namespace test_support;
using ex::bounded_consume;
auto finite_source(int &next, int end) {
  return [&next, end] {
    std::optional<int> item;
    if (next != end)
      item = next++;
    return inline_next<int>{std::move(item)};
  };
}
auto immediate_process() {
  return [](int &, std::size_t) { return inline_process{}; };
}

int main() {
  "configuration rejects zero and excessive windows"_test = [] {
    int n = 0;
    expect(throws<std::invalid_argument>([&] {
      bounded_consume<int>(finite_source(n, 1), immediate_process(), 0);
    }));
    expect(throws<std::invalid_argument>([&] {
      bounded_consume<int>(finite_source(n, 1), immediate_process(), 65537);
    }));
  };
  "construction connection and unstarted destruction do not pull"_test = [] {
    int n = 0;
    observation out;
    {
      auto work =
          bounded_consume<int>(finite_source(n, 2), immediate_process(), 1);
      auto op = ex::connect(std::move(work), sink{&out, {}});
      (void)op;
      expect(n == 0 && out.terminals == 0);
    }
    expect(n == 0 && out.terminals == 0);
  };
  "empty source and one terminal"_test = [] {
    int n = 0;
    observation out;
    auto op = ex::connect(
        bounded_consume<int>(finite_source(n, 0), immediate_process(), 4),
        sink{&out, {}});
    ex::start(op);
    expect(out.terminals == 1 && out.outcome == observation::kind::value);
    expect(out.report.received == 0u && out.report.next_starts == 1u);
  };
  "a million inline items use a trampoline"_test = [] {
    int n = 0;
    observation out;
    auto op = ex::connect(
        bounded_consume<int>(finite_source(n, 1000000), immediate_process(), 3),
        sink{&out, {}});
    ex::start(op);
    expect(out.terminals == 1 && out.report.completed == 1000000u);
    expect(out.report.next_starts == 1000001u);
  };
  "fast source pauses exactly at the occupied window"_test = [] {
    int n = 0;
    observation out;
    completion_gate gate;
    std::atomic<int> retired = 0;
    out.retired = &retired;
    auto process = [&](int &, std::size_t) {
      return gated_process{&gate, &retired};
    };
    auto op = ex::connect(bounded_consume<int>(finite_source(n, 9), process, 3),
                          sink{&out, {}});
    ex::start(op);
    expect(n == 3 && gate.pending() == 3u && out.terminals == 0);
    gate.complete_one();
    expect(n == 4 && gate.pending() == 3u && retired == 1);
    while (gate.complete_one()) {
    }
    expect(out.terminals == 1 && out.report.completed == 9u);
    expect(out.report.peak_occupied == 3u && out.retired_at_terminal == 9);
  };
  "move-only payloads remain live until process operation retirement"_test =
      [] {
        auto live = std::make_shared<std::atomic<int>>(0);
        int n = 0;
        int peak = 0;
        observation out;
        completion_gate gate;
        std::atomic<int> retired = 0;
        auto next = [&] {
          std::optional<tracked_item> item;
          if (n != 7)
            item.emplace(live, n++);
          peak = std::max(peak, live->load());
          return inline_next<tracked_item>{std::move(item)};
        };
        auto process = [&](tracked_item &item, std::size_t index) {
          expect(item.value == static_cast<int>(index));
          return gated_process{&gate, &retired};
        };
        auto op = ex::connect(bounded_consume<tracked_item>(next, process, 2),
                              sink{&out, {}});
        ex::start(op);
        expect(*live == 2 && n == 2);
        while (gate.complete_one()) {
        }
        expect(*live == 0 && peak == 2 && out.report.completed == 7u);
      };
  "prestop never invokes either factory"_test = [] {
    std::stop_source stop;
    stop.request_stop();
    int n = 0;
    observation out;
    auto op = ex::connect(
        bounded_consume<int>(finite_source(n, 10), immediate_process(), 2),
        sink{&out, stop.get_token()});
    ex::start(op);
    expect(n == 0 && out.terminals == 1 &&
           out.outcome == observation::kind::stopped);
  };
  "stop closes refill and waits for stop-ignoring children"_test = [] {
    std::stop_source stop;
    int n = 0;
    observation out;
    completion_gate gate;
    std::atomic<int> retired = 0;
    auto process = [&](int &, std::size_t) {
      return gated_process{&gate, &retired};
    };
    auto op = ex::connect(bounded_consume<int>(finite_source(n, 8), process, 3),
                          sink{&out, stop.get_token()});
    ex::start(op);
    stop.request_stop();
    expect(out.terminals == 0 && n == 3);
    gate.complete_one();
    expect(out.terminals == 0 && n == 3);
    while (gate.complete_one()) {
    }
    expect(out.terminals == 1 && out.outcome == observation::kind::stopped &&
           retired == 3);
  };
  "error drains siblings and takes precedence over external stop"_test = [] {
    std::stop_source stop;
    int n = 0;
    observation out;
    completion_gate gate;
    std::atomic<int> retired = 0;
    auto process = [&](int &, std::size_t) {
      return gated_process{&gate, &retired};
    };
    auto op = ex::connect(bounded_consume<int>(finite_source(n, 8), process, 3),
                          sink{&out, stop.get_token()});
    ex::start(op);
    stop.request_stop();
    gate.complete_one(true);
    expect(out.terminals == 0 && n == 3);
    while (gate.complete_one()) {
    }
    expect(out.terminals == 1 && out.outcome == observation::kind::error);
    expect(out.failure->phase == ex::consumption_phase::process &&
           out.failure->index == 0u);
  };
  "factory exceptions preserve cause and phase"_test = [] {
    int n = 0;
    observation out;
    auto next = [&]() -> inline_next<int> {
      ++n;
      throw std::runtime_error("source setup");
    };
    auto op = ex::connect(bounded_consume<int>(next, immediate_process(), 2),
                          sink{&out, {}});
    ex::start(op);
    expect(n == 1 && out.terminals == 1 &&
           out.outcome == observation::kind::error);
    expect(out.failure->phase == ex::consumption_phase::next_setup);
    expect(throws<std::runtime_error>(
        [&] { std::rethrow_exception(out.failure->cause); }));
  };
  "process factory exceptions release the received item"_test = [] {
    auto live = std::make_shared<std::atomic<int>>(0);
    observation out;
    auto next = [&] {
      return inline_next<tracked_item>{
          std::optional<tracked_item>{std::in_place, live, 1}};
    };
    auto process = [](tracked_item &, std::size_t) -> inline_process {
      throw std::runtime_error("process setup");
    };
    auto op = ex::connect(bounded_consume<tracked_item>(next, process, 2),
                          sink{&out, {}});
    ex::start(op);
    expect(*live == 0 && out.terminals == 1 &&
           out.outcome == observation::kind::error);
    expect(out.failure->phase == ex::consumption_phase::process_setup);
  };
  "terminal entry may destroy the public operation"_test = [] {
    int n = 0;
    observation out;
    auto work =
        bounded_consume<int>(finite_source(n, 7), immediate_process(), 1);
    using operation = decltype(ex::connect(std::move(work), sink{&out, {}}));
    std::optional<operation> owner;
    owner.emplace(ex::connect(std::move(work), sink{&out, {}}));
    out.owner = &owner;
    out.destroy_owner = [](void *p) noexcept {
      static_cast<std::optional<operation> *>(p)->reset();
    };
    ex::start(*owner);
    expect(!owner && out.terminals == 1 && out.report.completed == 7u);
  };
  "concurrent process completions refill each slot once"_test = [] {
    for (int round = 0; round != 25; ++round) {
      int n = 0;
      observation out;
      completion_gate gate;
      std::atomic<int> retired = 0;
      auto process = [&](int &, std::size_t) {
        return gated_process{&gate, &retired};
      };
      auto op =
          ex::connect(bounded_consume<int>(finite_source(n, 100), process, 4),
                      sink{&out, {}});
      ex::start(op);
      std::barrier start(5);
      std::array<std::jthread, 4> workers;
      for (auto &worker : workers)
        worker = std::jthread([&] {
          start.arrive_and_wait();
          for (int batch = 0; batch != 25; ++batch) {
            if (!gate.complete_one())
              std::terminate();
            start.arrive_and_wait();
          }
        });
      start.arrive_and_wait();
      for (int batch = 0; batch != 25; ++batch)
        start.arrive_and_wait();
      for (auto &worker : workers)
        worker.join();
      expect(out.terminals == 1 && out.report.completed == 100u &&
             retired == 100);
      expect(out.report.peak_occupied <= 4u);
    }
  };
  "pending source owns a slot and never gets a second concurrent next"_test =
      [] {
        int pulls = 0;
        observation out;
        completion_gate source;
        completion_gate processing;
        std::atomic<int> retired = 0;
        auto next = [&] {
          return gated_next{&source, pulls++ < 2 ? std::optional<int>{pulls}
                                                 : std::nullopt};
        };
        auto process = [&](int &, std::size_t) {
          return gated_process{&processing, &retired};
        };
        auto op =
            ex::connect(bounded_consume<int>(next, process, 2), sink{&out, {}});
        ex::start(op);
        expect(pulls == 1 && source.pending() == 1u &&
               processing.pending() == 0u);
        source.complete_one();
        expect(pulls == 2 && source.pending() == 1u &&
               processing.pending() == 1u);
        source.complete_one();
        expect(pulls == 2 && source.pending() == 0u &&
               processing.pending() == 2u);
        processing.complete_one();
        expect(pulls == 3 && source.pending() == 1u && out.terminals == 0);
        source.complete_one(); // EOF must still wait for the other processor.
        expect(out.terminals == 0);
        processing.complete_one();
        expect(out.terminals == 1 && out.report.completed == 2u);
      };
  "stop drains an outstanding source without starting processing"_test = [] {
    std::stop_source stop;
    observation out;
    completion_gate source;
    int pulls = 0;
    auto next = [&] {
      ++pulls;
      return gated_next{&source, 42};
    };
    auto op = ex::connect(bounded_consume<int>(next, immediate_process(), 3),
                          sink{&out, stop.get_token()});
    ex::start(op);
    stop.request_stop();
    expect(pulls == 1 && out.terminals == 0);
    source.complete_one();
    expect(out.terminals == 1 && out.outcome == observation::kind::stopped);
  };
  "source errors and connection exceptions have distinct phases"_test = [] {
    for (bool connect_failure : {false, true}) {
      observation out;
      auto next = [=] { return failing_next{connect_failure}; };
      auto op = ex::connect(bounded_consume<int>(next, immediate_process(), 2),
                            sink{&out, {}});
      ex::start(op);
      expect(out.terminals == 1 && out.outcome == observation::kind::error);
      expect(out.failure->phase == (connect_failure
                                        ? ex::consumption_phase::next_setup
                                        : ex::consumption_phase::next));
    }
  };
  "process connection failure retires input"_test = [] {
    auto live = std::make_shared<std::atomic<int>>(0);
    observation out;
    auto next = [&] {
      return inline_next<tracked_item>{
          std::optional<tracked_item>{std::in_place, live, 1}};
    };
    auto process = [](tracked_item &, std::size_t) {
      return failing_process{};
    };
    auto op = ex::connect(bounded_consume<tracked_item>(next, process, 2),
                          sink{&out, {}});
    ex::start(op);
    expect(*live == 0 && out.terminals == 1 &&
           out.outcome == observation::kind::error);
    expect(out.failure->phase == ex::consumption_phase::process_setup);
  };
  "cancel racing process completions still drains exactly once"_test = [] {
    for (int round = 0; round != 50; ++round) {
      std::stop_source stop;
      observation out;
      completion_gate gate;
      std::atomic<int> retired = 0;
      int n = 0;
      auto process = [&](int &, std::size_t) {
        return gated_process{&gate, &retired, true};
      };
      auto op =
          ex::connect(bounded_consume<int>(finite_source(n, 100), process, 4),
                      sink{&out, stop.get_token()});
      ex::start(op);
      std::barrier start(3);
      std::jthread canceller([&] {
        start.arrive_and_wait();
        stop.request_stop();
      });
      std::jthread completer([&] {
        start.arrive_and_wait();
        gate.complete_one();
      });
      start.arrive_and_wait();
      canceller.join();
      completer.join();
      while (gate.complete_one()) {
      }
      expect(out.terminals == 1);
      expect(out.outcome == observation::kind::stopped ||
             out.outcome == observation::kind::value);
    }
  };
  "synchronous cancellation callbacks retire before outer completion"_test =
      [] {
        std::stop_source stop;
        int n = 0;
        observation out;
        std::atomic<int> retired = 0;
        out.retired = &retired;
        auto process = [&](int &, std::size_t) {
          return cancelled_process{&retired};
        };
        auto op =
            ex::connect(bounded_consume<int>(finite_source(n, 100), process, 4),
                        sink{&out, stop.get_token()});
        ex::start(op);
        expect(n == 4 && out.terminals == 0);
        stop.request_stop();
        expect(out.terminals == 1 && out.outcome == observation::kind::stopped);
        expect(retired == 4 && out.retired_at_terminal == 4 && n == 4);
      };
  "reentrant stop during source factory leaves child unstarted"_test = [] {
    std::stop_source stop;
    observation out;
    int pulls = 0;
    auto next = [&] {
      ++pulls;
      stop.request_stop();
      return inline_next<int>{42};
    };
    auto op = ex::connect(bounded_consume<int>(next, immediate_process(), 4),
                          sink{&out, stop.get_token()});
    ex::start(op);
    expect(pulls == 1 && out.terminals == 1 &&
           out.outcome == observation::kind::stopped);
  };

  "completion reentering a factory neither nests a pull nor loses refill"_test =
      [] {
        int n = 0;
        completion_gate gate;
        observation out;
        std::atomic<int> retired{};
        auto process = [&](int &, std::size_t index) {
          if (index == 1) {
            expect(gate.complete_one());
            expect(n == 2 && !retired);
          }
          return gated_process{&gate, &retired};
        };
        auto op =
            ex::connect(bounded_consume<int>(finite_source(n, 3), process, 2),
                        sink{&out, {}});
        ex::start(op);
        expect(n == 3 && retired == 1 && gate.pending() == 2u);
        expect(gate.complete_one() && gate.complete_one());
        expect(out.terminals == 1 && out.report.completed == 3u &&
               retired == 3);
      };
  "stop may destroy the facade while its own callback is retiring"_test = [] {
    int n = 0;
    std::stop_source stop;
    observation out;
    std::atomic<int> retired{};
    auto process = [&](int &, std::size_t) {
      return cancelled_process{&retired};
    };
    auto sender = bounded_consume<int>(finite_source(n, 3), process, 2);
    using op_type = ex::connect_result_t<decltype(sender), sink>;
    std::optional<op_type> op;
    op.emplace(ex::connect(std::move(sender), sink{&out, stop.get_token()}));
    out.owner = &op;
    out.destroy_owner = [](void *p) noexcept {
      static_cast<std::optional<op_type> *>(p)->reset();
    };
    ex::start(*op);
    stop.request_stop();
    expect(!op && retired == 2 && n == 2 && out.terminals == 1 &&
           out.outcome == observation::kind::stopped);
  };
}
