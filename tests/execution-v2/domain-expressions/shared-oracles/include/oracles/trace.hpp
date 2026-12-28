#pragma once
#include <array>
#include <cstddef>
#include <exception>
namespace common_oracles {
enum class event_kind {
  domain_ctor,
  domain_dtor,
  node_ctor,
  node_move,
  node_copy,
  node_dtor,
  call,
  observe,
  guard_ctor,
  guard_dtor,
  finish,
  caught
};
struct event {
  event_kind kind{};
  int stage{};
  int id{};
  bool operator==(const event &) const = default;
};
struct trace {
  std::array<event, 8192> events{};
  std::array<int, 256> live{};
  int used = 0;
  int next_id = 0;
  int moves = 0;
  int copies = 0;
  int guards = 0;
  int fail_call = -1;
  int fail_domain = -1;
  int fail_guard = -1;
  bool threw = false;
  void record(event_kind kind, int stage, int id = 0) noexcept {
    if (used == static_cast<int>(events.size()))
      std::terminate();

    events[static_cast<std::size_t>(used++)] = {kind, stage, id};
  }
  bool balanced() const noexcept {
    for (auto count : live)
      if (count)
        return false;

    return guards == 0;
  }
  bool same_events(const trace &other) const noexcept {
    if (used != other.used)
      return false;
    for (int i = 0; i != used; ++i)
      if (events[static_cast<std::size_t>(i)] !=
          other.events[static_cast<std::size_t>(i)])
        return false;

    return true;
  }
};
inline thread_local trace *active = nullptr;
struct expected_failure : std::exception {};
template <int Stage, bool Enabled, bool Throwing = false> struct guard {
  guard() noexcept(!Throwing) {
    if constexpr (Enabled)
      active->record(event_kind::guard_ctor, Stage);
    if constexpr (Throwing)
      if (active->fail_guard == Stage)
        throw expected_failure{};
    if constexpr (Enabled)
      ++active->guards;
  }
  ~guard() {
    if constexpr (Enabled) {
      active->record(event_kind::guard_dtor, Stage);
      --active->guards;
    }
  }
};
template <class F>
trace capture(F invoke, int fail_call = -1, int fail_domain = -1) {
  trace result;

  result.fail_call = fail_call;
  result.fail_domain = fail_domain;
  active = &result;
  try {
    invoke(result);
    result.record(event_kind::finish, 42);
  } catch (const expected_failure &) {
    result.threw = true;

    result.record(event_kind::caught, 0);
  }

  active = nullptr;

  return result;
}
} // namespace common_oracles
