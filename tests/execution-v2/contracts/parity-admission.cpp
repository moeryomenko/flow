#include "bounded-support.hpp"
#include <barrier>
#include <string_view>
#include <thread>

namespace {
using namespace test_support;
struct scheduler {
  using scheduler_concept = ex::scheduler_tag;
  completion_gate *gate;
  bool operator==(const scheduler &) const noexcept = default;
  auto schedule() const noexcept { return gated_process{gate, nullptr, false}; }
  auto query(ex::get_forward_progress_guarantee_t) const noexcept {
    return ex::forward_progress_guarantee::weakly_parallel;
  }
};
auto process = [](int &, std::size_t) { return inline_process{}; };
template <bool First> bool admission(int mode) {
  int pulls{};
  auto next = [&] {
    ++pulls;
    return inline_next<int>{std::nullopt};
  };
  ex::async_semaphore quota(1);

  completion_gate gate;
  scheduler sch{&gate};
  auto source = [&] {
    if constexpr (First)
      return ex::admit_with(quota, ex::admit_on(sch, next));
    else
      return ex::admit_on(sch, ex::admit_with(quota, next));
  }();
  std::stop_source stop;

  observation result;

  auto op = ex::connect(ex::bounded_consume<int>(std::move(source), process, 1),
                        sink{&result, stop.get_token()});
  if (mode == 3)
    stop.request_stop();

  ex::start(op);
  if (mode != 3) {
    if (pulls || gate.pending() != 1 || bool(quota.try_acquire()) == First)
      return false;
    if (mode == 1)
      stop.request_stop();
    if (!gate.complete_one(mode == 2))
      return false;
  }

  using kind = observation::kind;

  return result.terminals == 1 && pulls == (mode == 0) && quota.try_acquire() &&
         result.outcome == (mode == 0   ? kind::value
                            : mode == 2 ? kind::error
                                        : kind::stopped);
}
bool nested() {
  ex::async_semaphore sem[]{ex::async_semaphore(1), ex::async_semaphore(1)};

  auto next = [] { return inline_next<int>{std::nullopt}; };
  auto inner = ex::admit_with(sem[1], next);
  try {
    (void)ex::admit_with(sem[1], ex::admit_on(ex::inline_scheduler{}, inner));
    return false;
  } catch (const std::invalid_argument &) {
  }

  auto source = ex::admit_with(sem[0], inner);

  observation result;
  auto op = ex::connect(ex::bounded_consume<int>(source, process, 1),
                        sink{&result, {}});
  ex::start(op);

  return result.terminals == 1 && result.outcome == observation::kind::value &&
         sem[0].try_acquire() && sem[1].try_acquire();
}
struct typed {
  using receiver_concept = ex::receiver_tag;
  int *result;
  void set_value(ex::consumption_report) && noexcept { std::terminate(); }
  void set_stopped() && noexcept { std::terminate(); }
  void set_error(ex::consumption_error<std::exception_ptr>) && noexcept {
    std::terminate();
  }
  void set_error(ex::consumption_error<int> e) && noexcept {
    if (e.index == 0 && e.phase == ex::consumption_phase::commit &&
        e.cause == 123)
      ++*result;
  }
};
bool commit() {
  int hits{};

  auto s = ex::bounded_consume(
      ex::iterate(std::vector{1, 2}), process, ex::consumption_limits{2},
      ex::detail::fixed_reservation{},
      ex::async_commit([](int &, std::size_t) { return ex::just_error(123); }));

  static_assert(ex::detail::sender_to<decltype(s), typed>);

  auto op = ex::connect(std::move(s), typed{&hits});
  ex::start(op);

  return hits == 1;
}
bool race_and_retire() {
  ex::async_semaphore permit(1);

  completion_gate gate;

  std::stop_source stop;

  observation result;

  flow::native_detail::detail::child_retirement *tail{};

  auto next = ex::admit_with(permit, [] { return inline_next<int>{1}; });
  auto work = ex::bounded_consume<int>(
      next,
      [&](int &, std::size_t) {
        return ex::let_value(
            ex::read_env([&](const auto &env) noexcept {
              tail = &env.query(ex::detail::retirement_query{});
              tail->retain();

              return 0;
            }),
            [&](int &) { return gated_process{&gate, nullptr, true}; });
      },
      1);

  using operation = decltype(ex::connect(std::move(work), sink{}));

  std::optional<operation> owner;
  owner.emplace(ex::connect(std::move(work), sink{&result, stop.get_token()}));
  result.owner = &owner;
  result.destroy_owner = [](void *p) noexcept {
    static_cast<std::optional<operation> *>(p)->reset();
  };

  ex::start(*owner);

  if (!tail || gate.pending() != 1 || permit.try_acquire())
    return false;

  std::barrier ready(2);
  std::jthread cancel([&] {
    ready.arrive_and_wait();

    stop.request_stop();
  });
  ready.arrive_and_wait();

  const bool completed = gate.complete_one(true);

  cancel.join();

  if (!completed || result.terminals || permit.try_acquire())
    return false;

  tail->release();

  auto credit = permit.try_acquire();

  return !owner && result.terminals == 1 && result.failure &&
         result.failure->index == 0 && credit && !permit.try_acquire();
}
bool closed_quota() {
  ex::async_semaphore quota(1);
  auto held = quota.try_acquire();

  int reads{};
  auto next = ex::admit_with(quota, [&] {
    ++reads;
    return inline_next<int>{std::nullopt};
  });

  observation result;
  auto op = ex::connect(ex::bounded_consume<int>(next, process, 1),
                        sink{&result, {}});
  ex::start(op);

  if (result.terminals)
    return false;

  quota.close();

  held.reset();

  return !reads && !quota.try_acquire() && result.terminals == 1 &&
         result.outcome == observation::kind::stopped;
}
bool drain() {
  ex::async_semaphore quota(1);

  observation result;

  std::stop_source stop;

  std::atomic<int> retired{};

  completion_gate gate;

  auto source = ex::admit_with(quota, [] { return inline_next<int>{1}; });
  auto work =
      ex::bounded_consume<int>(source, process, ex::consumption_limits{1},
                               ex::detail::fixed_reservation{},
                               ex::async_commit([&](int &, std::size_t) {
                                 return gated_process{&gate, &retired, true};
                               }));
  auto op = ex::connect(std::move(work), sink{&result, stop.get_token()});
  ex::start(op);

  stop.request_stop();

  if (quota.try_acquire() || result.terminals || !gate.complete_one(true))
    return false;

  return result.terminals == 1 && retired == 1 && result.failure &&
         result.failure->phase == ex::consumption_phase::commit &&
         result.failure->index == 0 && quota.try_acquire();
}
} // namespace
int main(int argc, char **argv) {
  if (argc != 2)
    return 2;

  const std::string_view id(argv[1]);
  if (id == "P0-05") {
    for (int mode = 0; mode != 4; ++mode)
      if (!admission<true>(mode) || !admission<false>(mode))
        return 1;

    return !(nested() && closed_quota());
  }
  if (id == "P0-06")
    return !(drain() && race_and_retire());
  if (id == "P2-08")
    return !commit();

  return 2;
}
