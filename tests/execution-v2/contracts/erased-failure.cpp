#include "lifetime-fixture.hpp"

#include <boost/ut.hpp>

#include <cstddef>
#include <new>
#include <utility>

namespace lifetime {
// Restrict the fault to the calling thread, the exact queried layout and
// the first matching request inside connect. Never arm it during assertions.
struct allocation_fault {
  std::size_t bytes;
  std::size_t alignment;
  bool fired{};

  explicit allocation_fault(flow::execution::erased_storage_requirements sizes)
      : bytes(sizes.bytes),
        alignment(sizes.alignment > __STDCPP_DEFAULT_NEW_ALIGNMENT__
                      ? sizes.alignment
                      : 0) {}
};

thread_local allocation_fault *armed{};
thread_local std::size_t requests{};

void check_request(std::size_t bytes, std::size_t alignment) {
  ++requests;
  if (armed && armed->bytes == bytes && armed->alignment == alignment) {
    armed->fired = true;
    armed = nullptr;
    throw std::bad_alloc{};
  }
}

struct injection {
  explicit injection(allocation_fault &fault) noexcept { armed = &fault; }
  ~injection() { armed = nullptr; }
};
} // namespace lifetime

namespace {
using namespace lifetime;
using boost::ut::expect;

template <std::size_t Alignment> void fail_and_recover() {
  ledger model, receiver;
  {
    erased work{source<Alignment>{model}};
    sink target{receiver};
    allocation_fault fault{work.requirements<sink>().value()};
    expect((fault.alignment != 0) ==
           (Alignment > __STDCPP_DEFAULT_NEW_ALIGNMENT__));

    bool caught = false;
    try {
      injection guard{fault};
      (void)ex::connect(std::move(work), std::move(target));
    } catch (const std::bad_alloc &) {
      caught = true;
    }
    expect(fault.fired && caught);
  }
  expect(model.connects == 0 && model.starts == 0);
  expect(receiver.values == 0 && receiver.stops == 0);
  expect(model.balanced() && receiver.balanced());

  ledger next, destination;
  {
    erased fresh{source<Alignment>{next}};
    auto op = ex::connect(std::move(fresh), sink{destination});
    ex::start(op);
  }
  expect(next.connects == 1 && next.starts == 1);
  expect(destination.values == 1 && destination.stops == 0);
  expect(next.balanced() && destination.balanced());
}

struct scheduler : ex::inline_scheduler {
  instance object;

  explicit scheduler(ledger &log) noexcept : object(log) {}
  scheduler(const scheduler &other) noexcept : object(*other.object.log) {}
  scheduler &operator=(const scheduler &) noexcept { return *this; }
};

void borrowed_views() {
  ledger receiver, resource;
  {
    sink target{receiver};
    scheduler underlying{resource};
    const auto target_id = target.object.id;
    const auto scheduler_id = underlying.object.id;
    {
      ex::any_receiver<channels> borrowed{target};
      ex::any_scheduler<> view{underlying};
      auto op = ex::connect(ex::schedule(view), std::move(borrowed));
      ex::start(op);
    }
    expect(receiver.live[target_id] && receiver.releases == 0);
    expect(resource.live[scheduler_id]);
    expect(receiver.values == 1 && receiver.stops == 0);
  }
  expect(receiver.balanced());
  expect(resource.created == resource.destroyed);
}
} // namespace

int main() {
  using namespace boost::ut;

  "L5 ordinary allocation failure"_test = fail_and_recover<alignof(void *)>;
  "L5 over-aligned allocation failure"_test = fail_and_recover<64>;
  "L5 erased receiver and scheduler only borrow"_test = borrowed_views;
  "inline conditional construction and delivery need no allocation"_test = [] {
    ledger result;
    const auto before = requests;
    {
      auto arm = ex::then([](int) noexcept {});
      auto s = ex::just(7) |
               ex::if_then_else([](int v) noexcept { return v > 0; }, arm, arm);
      auto op = ex::connect(std::move(s), sink{result});
      ex::start(op);
    }
    const auto after = requests;
    expect(after == before && result.values == 1 && result.balanced());
  };
}
