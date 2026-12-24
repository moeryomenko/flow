#include "accept/batch.hpp"

#include <boost/ut.hpp>
#include <cerrno>
#include <exception>
#include <iostream>

int main() try {
  using namespace boost::ut;
  using sched_flow::io::uring::direct_accept::batch;
  using sched_flow::io::uring::direct_accept::slots;

  "cancel ACK preserves late accepted slots in completion order"_test = [] {
    batch accepts;
    expect(!accepts.next_slot());
    expect(accepts.target({1, IORING_CQE_F_MORE | IORING_CQE_F_SOCK_NONEMPTY}));
    expect(accepts.cancel_started());
    expect(accepts.cancel_done({-EALREADY, 0}));
    expect(!accepts.next_slot());
    expect(!accepts.reusable());
    expect(!accepts.target({1, IORING_CQE_F_MORE}));
    expect(!accepts.target({2, IORING_CQE_F_MORE}));
    expect(accepts.target({0, IORING_CQE_F_MORE}));
    expect(accepts.target({-ECANCELED, 0}));
    expect(!accepts.target({0, 0}));
    expect(eq(accepts.next_slot().value_or(slots), 1U));
    expect(!accepts.reusable());
    expect(accepts.closed(1));
    expect(!accepts.reusable());
    expect(eq(accepts.next_slot().value_or(slots), 0U));
    expect(!accepts.closed(1));
    expect(accepts.closed(0));
    expect(accepts.reusable());
  };

  "target final waits for cancel ACK and the last direct close"_test = [] {
    batch accepts;
    expect(accepts.target({0, IORING_CQE_F_MORE}));
    expect(accepts.cancel_started());
    expect(!accepts.target({-ECANCELED, IORING_CQE_F_MORE}));
    expect(accepts.target({-ENFILE, IORING_CQE_F_SOCK_NONEMPTY}));
    expect(eq(accepts.error(), ENFILE));
    expect(!accepts.next_slot());
    expect(!accepts.reusable());
    expect(accepts.cancel_done({-ENOENT, 0}));
    expect(eq(accepts.next_slot().value_or(slots), 0U));
    expect(accepts.closed(0));
    expect(accepts.reusable());
  };

  "empty canceled range needs a valid final ACK before reuse"_test = [] {
    batch accepts;
    expect(accepts.cancel_started());
    expect(accepts.target({-ECANCELED, 0}));
    expect(!accepts.reusable());
    expect(!accepts.cancel_done({0, IORING_CQE_F_MORE}));
    expect(accepts.cancel_done({0, 0}));
    expect(accepts.reusable());
  };

  return cfg<override>.run();
} catch (const std::exception &error) {
  std::cerr << "direct accept model: " << error.what() << '\n';

  return 1;
}
