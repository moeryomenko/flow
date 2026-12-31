#include "lifetime-fixture.hpp"

#include <boost/ut.hpp>

#include <array>
#include <cstddef>
#include <span>
#include <utility>

namespace {
using namespace lifetime;
using boost::ut::expect;

enum class failure { wrap, associate, copy };

struct trace {
  ledger wrapped;
  failure point;
  struct injected {
    const trace *origin;
    failure site;
  };
  int wraps{};
  int attempts{};
  bool live_at_attempt{};
  bool acquired_copy{};
  bool copied_after_acquire{};

  explicit trace(failure where) : point(where) {}
};

struct wrapped : source<> {
  trace *events;
  explicit wrapped(trace &log) noexcept : source(log.wrapped), events(&log) {}
  wrapped(wrapped &&) noexcept = default;

  [[noreturn]] static trace &fail(trace &log) {
    log.copied_after_acquire = log.acquired_copy;
    throw trace::injected{&log, failure::copy};
  }

  wrapped(const wrapped &other) : wrapped(fail(*other.events)) {}
};

using scope = ex::simple_counting_scope;
using lease = decltype(std::declval<scope::token>().try_associate());

struct association {
  lease held;
  trace *events{};

  explicit operator bool() const noexcept { return bool(held); }
  association try_associate() const noexcept {
    auto acquired = held.try_associate();
    events->acquired_copy = bool(acquired);
    return {std::move(acquired), events};
  }
};

struct token {
  scope::token real;
  trace *events;

  wrapped wrap(decltype(ex::just())) const {
    ++events->wraps;
    if (events->point == failure::wrap)
      throw trace::injected{events, failure::wrap};
    return wrapped{*events};
  }

  association try_associate() const {
    ++events->attempts;
    auto &log = events->wrapped;
    events->live_at_attempt = log.created > log.destroyed && !log.releases;
    auto acquired = real.try_associate();
    if (events->point == failure::associate)
      throw trace::injected{events, failure::associate};
    return {std::move(acquired), events};
  }
};
static_assert(ex::scope_token<token>);

struct joined {
  using receiver_concept = ex::receiver_tag;
  int *calls;
  auto get_env() const noexcept {
    return ex::prop{ex::get_start_scheduler, ex::inline_scheduler{}};
  }
  void set_value() && noexcept { ++*calls; }
};

template <class F> void check_exception(trace &log, F action) {
  try {
    action();
    expect(false);
  } catch (const trace::injected &error) {
    expect(error.origin == &log && error.site == log.point);
  }
}

void creation_failure(failure where) {
  scope group;
  trace log{where};
  check_exception(log, [&] {
    (void)ex::associate(ex::just(), token{group.get_token(), &log});
  });

  expect(log.wraps == 1);
  if (where == failure::associate) {
    expect(log.attempts == 1 && log.live_at_attempt);
    expect(log.wrapped.balanced());
  } else {
    expect(log.attempts == 0 && log.wrapped.created == 0);
  }
  expect(log.wrapped.connects == 0 && log.wrapped.starts == 0);
  expect(ex::sync_wait(group.join()).has_value());
}

// Keep every other property fixed while varying one erasure constraint.
template <std::size_t Size = 1, std::size_t Align = 1, bool ThrowMove = false,
          bool ThrowConnect = false>
struct alignas(Align) probe {
  using sender_concept = ex::sender_tag;
  std::array<std::byte, Size> storage{};

  probe() = default;
  probe(const probe &) noexcept(ThrowMove) {}
  probe(probe &&) noexcept(!ThrowMove) {}

  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    return channels{};
  }

  template <class R> auto connect(R receiver) && noexcept(!ThrowConnect) {
    return ex::connect(ex::just(), std::move(receiver));
  }
};

template <class S>
concept erasable = requires(S &&work) { erased{std::forward<S>(work)}; };

static_assert(erasable<probe<>> && noexcept(erased{probe<>{}}));
static_assert(!erasable<probe<erased::inline_capacity + 1>>);
static_assert(!erasable<probe<1, 2 * erased::inline_alignment>>);
static_assert(!erasable<const probe<> &>);
// The lvalue copies without throwing, but the model must still move.
static_assert(!erasable<const probe<1, 1, true> &>);
static_assert(!erasable<probe<1, 1, false, true>>);

void checked_connection() {
  ledger model, receiver;
  {
    erased initial{source<64>{model}};
    auto work = std::move(initial);
    const auto empty = initial.requirements<sink>();
    expect(!empty && empty.error() == ex::erased_storage_error::empty_sender);
    sink target{receiver};
    const auto layout = work.requirements<sink>().value();
    alignas(64) std::array<std::byte, 1024> bytes{};
    expect(layout.alignment == 64 && layout.bytes < bytes.size());
    if (layout.alignment != 64 || layout.bytes >= bytes.size())
      return;

    const auto before = model.created;
    const auto reject = [&](std::span<std::byte> backing,
                            ex::erased_storage_error error) {
      auto result = work.connect_checked(backing, std::move(target));
      expect(!result && result.error() == error);
      expect(work.requirements<sink>().has_value());
      expect(model.created == before && model.connects == 0 &&
             model.releases == 0 && model.starts == 0);
      expect(receiver.created == 1 && receiver.destroyed == 0 &&
             receiver.values == 0 && receiver.stops == 0);
      expect(target.resource.releases == &receiver.releases);
    };
    const auto span = std::span{bytes};
    reject(span.first(layout.bytes - 1),
           ex::erased_storage_error::short_backing);
    reject(span.subspan(1, layout.bytes),
           ex::erased_storage_error::misaligned_backing);

    {
      auto result =
          work.connect_checked(span.first(layout.bytes), std::move(target));
      auto op = std::move(result).value();
      expect(model.connects == 1 && model.starts == 0 && !model.releases);
      expect(!receiver.releases && !receiver.values);
      ex::start(op);
    }
    expect(model.releases == 1 && receiver.releases == 1);
  }
  expect(model.balanced() && receiver.balanced());
  expect(model.starts == 1 && receiver.values == 1 && receiver.stops == 0);
}
} // namespace

int main() {
  using namespace boost::ut;

  "L1 try_associate unwinds the already constructed wrapped sender"_test = [] {
    creation_failure(failure::associate);
  };
  "L2 wrap failure precedes association"_test = [] {
    creation_failure(failure::wrap);
  };
  "L2 refusal destroys the wrapper and stops only on start"_test = [] {
    scope group;
    group.close();
    trace log{failure::copy};
    ledger receiver;
    {
      auto work = ex::associate(ex::just(), token{group.get_token(), &log});
      expect(log.attempts == 1 && log.live_at_attempt &&
             log.wrapped.balanced());
      auto op = ex::connect(std::move(work), sink{receiver});
      expect(receiver.stops == 0);
      ex::start(op);
    }
    expect(log.wrapped.connects == 0 && log.wrapped.starts == 0);
    expect(receiver.stops == 1 && receiver.values == 0 && receiver.balanced());
    expect(ex::sync_wait(group.join()).has_value());
  };
  "L2 failed copy releases only the fresh lease"_test = [] {
    scope group;
    trace log{failure::copy};
    ledger receiver;
    int calls{};
    auto join = ex::connect(group.join(), joined{&calls});
    auto work = ex::associate(ex::just(), token{group.get_token(), &log});
    check_exception(log, [&] { auto copy = work; });
    expect(log.copied_after_acquire && !log.wrapped.releases);
    group.close();
    ex::start(join);
    expect(calls == 0);
    {
      auto moved = std::move(work);
      auto op = ex::connect(std::move(moved), sink{receiver});
      ex::start(op);
      expect(receiver.values == 1 && receiver.stops == 0);
    }
    expect(calls == 1);
    expect(log.wrapped.connects == 1 && log.wrapped.starts == 1);
    expect(log.wrapped.balanced() && receiver.balanced());
  };
  "L3 supported inline model connects and runs"_test = [] {
    expect(ex::sync_wait(erased{probe<>{}}).has_value());
  };
  "L4 checked failures preserve both inputs for retry"_test =
      checked_connection;
}
