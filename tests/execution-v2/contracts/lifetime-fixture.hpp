#pragma once

#include <flow/execution/extensions.hpp>

#include <array>
#include <cstddef>
#include <cstdlib>
#include <utility>

namespace lifetime {
namespace ex = flow::execution;
using channels = ex::completion_signatures<ex::set_value_t()>;
using erased = ex::any_sender<channels>;

// A moved-from object still has its own identity and a legitimate destructor.
// Ownership of the resource, in contrast, follows the move.
struct ledger {
  std::array<bool, 64> live{};
  std::size_t created{};
  std::size_t destroyed{};
  int releases{};
  int connects{};
  int starts{};
  int values{};
  int stops{};

  bool balanced() const noexcept {
    return created != 0 && created == destroyed && releases == 1;
  }
};

struct instance {
  ledger *log;
  std::size_t id;

  explicit instance(ledger &events) noexcept
      : log(&events), id(events.created++) {
    if (id >= log->live.size())
      std::abort();

    log->live[id] = true;
  }
  instance(instance &&other) noexcept : instance(*other.log) {}
  ~instance() {
    if (!std::exchange(log->live[id], false))
      std::abort();

    ++log->destroyed;
  }
};

struct owner {
  int *releases;

  explicit owner(ledger &events) noexcept : releases(&events.releases) {}
  owner(owner &&other) noexcept
      : releases(std::exchange(other.releases, nullptr)) {}
  ~owner() {
    if (releases)
      ++*releases;
  }
};

struct sink {
  using receiver_concept = ex::receiver_tag;
  instance object;
  owner resource;

  explicit sink(ledger &events) noexcept : object(events), resource(events) {}
  void set_value() && noexcept { ++object.log->values; }
  void set_stopped() && noexcept { ++object.log->stops; }
};

template <std::size_t Alignment = alignof(std::max_align_t)> struct source {
  using sender_concept = ex::sender_tag;
  instance object;
  owner resource;

  explicit source(ledger &events) noexcept : object(events), resource(events) {}

  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    return channels{};
  }

  template <class R> struct alignas(Alignment) operation {
    using operation_state_concept = ex::operation_state_tag;
    instance object;
    owner resource;
    R destination;

    void start() & noexcept {
      ++object.log->starts;
      ex::set_value(std::move(destination));
    }
  };

  template <class R> auto connect(R receiver) && noexcept {
    ++object.log->connects;

    return operation<R>{instance{*object.log}, std::move(resource),
                        std::move(receiver)};
  }
};
} // namespace lifetime
