#include "../../src/memory/credit_ledger.hpp"

#include <boost/ut.hpp>

#include <array>
#include <limits>

namespace {

using namespace sched_flow::memory::detail;
using namespace boost::ut;

void test_debt_and_shrink() {
  std::array<credit_owner_storage, 2> slots{};
  credit_ledger ledger{slots, 20};
  auto const first = ledger.attach(0).value();
  auto const second = ledger.attach(1).value();

  expect(!ledger.attach(0));
  expect(fatal(ledger.grow(first, 15)));
  expect(fatal(ledger.grow(second, 5)));

  auto const live = ledger.reserve(first, 8).value();

  expect(ledger.publish(live));
  expect(!ledger.publish(live));

  auto const inflight = ledger.reserve(first, 7).value();

  expect(eq(ledger.snapshot(first).value().reserved, std::size_t{7}));
  ledger.set_budget(12);
  expect(eq(ledger.debt(), std::size_t{8}));
  expect(!ledger.grow(second, 6));
  expect(!ledger.reserve(second, 1));

  auto const old_shrink = ledger.request_shrink(first, 10).value();
  auto const shrink = ledger.request_shrink(first, 7).value();

  expect(!ledger.acknowledge(old_shrink));
  expect(!ledger.acknowledge(shrink));
  expect(!ledger.publish(inflight));
  expect(!ledger.acknowledge(shrink));
  expect(ledger.release_cached(first, 1));
  expect(ledger.acknowledge(shrink));
  expect(!ledger.acknowledge(shrink));
  expect(eq(ledger.debt(), std::size_t{}));
  expect(eq(ledger.committed(), std::size_t{12}));
  expect(!ledger.reserve(first, 1));
  expect(ledger.reserve(second, 5).has_value());
}

void test_transfer_and_delayed_growth() {
  std::array<credit_owner_storage, 2> slots{};
  credit_ledger ledger{slots, 20};
  auto const source = ledger.attach(0).value();
  auto const destination = ledger.attach(1).value();

  expect(fatal(ledger.grow(source, 12)));
  expect(fatal(ledger.grow(destination, 8)));
  expect(ledger.publish(ledger.reserve(source, 12).value()));

  auto const reservation = ledger.reserve(destination, 6).value();

  expect(!ledger.transfer_cached(source, destination, 3));
  expect(eq(ledger.snapshot(source).value().cached, std::size_t{12}));
  expect(ledger.transfer_cached(source, destination, 2));
  expect(eq(ledger.snapshot(destination).value().cached, std::size_t{2}));
  expect(eq(ledger.snapshot(source).value().cached, std::size_t{10}));
  expect(ledger.cancel(reservation));
  expect(!ledger.cancel(reservation));

  auto const shrink = ledger.request_shrink(source, 0).value();

  expect(!ledger.grow(destination, 9));
  expect(ledger.transfer_cached(source, destination, 6));
  expect(!ledger.acknowledge(shrink));
  expect(ledger.release_cached(source, 4));
  expect(ledger.acknowledge(shrink));
  expect(ledger.grow(destination, 20));
  expect(ledger.detach(source));

  auto const successor = ledger.attach(0).value();

  expect(neq(successor.generation, source.generation));

  expect(!ledger.release_cached(source, 0));
  expect(!ledger.acknowledge(shrink));
}

void test_maximum_and_budget_recovery() {
  constexpr auto max = std::numeric_limits<std::size_t>::max();

  std::array<credit_owner_storage, 2> slots{};
  credit_ledger ledger{slots, max};
  auto const first = ledger.attach(0).value();
  auto const second = ledger.attach(1).value();

  expect(fatal(ledger.grow(first, max)));
  expect(!ledger.grow(second, 1));

  auto const ticket = ledger.reserve(first, max).value();
  ledger.set_budget(0);
  expect(eq(ledger.debt(), max));
  ledger.set_budget(max);
  expect(!ledger.publish(ticket));
  expect(eq(ledger.snapshot(first).value().reserved, std::size_t{}));
  expect(ledger.publish(ledger.reserve(first, max).value()));
  expect(!ledger.reserve(first, 1));
}
} // namespace

int main() {
  "budget debt retires after the exact shrink acknowledgement"_test =
      &test_debt_and_shrink;
  "credit transfer allows growth after release and invalidates old owners"_test =
      &test_transfer_and_delayed_growth;
  "maximum reservations survive budget recovery without stale tickets"_test =
      &test_maximum_and_budget_recovery;
  return cfg<override>.run();
}
