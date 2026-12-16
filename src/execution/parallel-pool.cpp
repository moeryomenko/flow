#include "parallel-pool.hpp"

#include "../cpu/workers/hosted-parallel.hpp"

#include <sched-flow/detail/execution/wait-assist.hpp>

#include <atomic>
#include <exception>
#include <limits>
#include <memory>
#include <new>
#include <stdexcept>
#include <utility>

namespace flow::execution::detail {
namespace {

using ::sched_flow::native_detail::hosted_parallel_access;
using ::sched_flow::native_detail::hosted_parallel_work;
using ::sched_flow::native_detail::detail::pool_publication;
using parallel_scheduler_replacement::bulk_item_receiver_proxy;
using parallel_scheduler_replacement::receiver_proxy;

struct scratch_memory {
  std::byte *address;
  bool heap;

  void release(std::size_t alignment) const noexcept {
    if (heap)
      ::operator delete(address, std::align_val_t{alignment});
  }
};

auto acquire_scratch(std::span<std::byte> storage, std::size_t bytes,
                     std::size_t alignment) -> scratch_memory {
  void *address = storage.data();
  auto available = storage.size();

  const bool heap =
      available < bytes || !std::align(alignment, bytes, address, available);
  if (heap)
    address = ::operator new(bytes, std::align_val_t{alignment});

  return {static_cast<std::byte *>(address), heap};
}

bool stopped(const std::optional<inplace_stop_token> &token) noexcept {
  return token && token->stop_requested();
}

auto stop_token(const receiver_proxy &receiver) noexcept {
  return receiver.try_query<inplace_stop_token>(get_stop_token);
}

void complete(receiver_proxy &receiver, bool stop) noexcept {
  if (stop)
    receiver.set_stopped();
  else
    receiver.set_value();
}

void reject(receiver_proxy &receiver, pool_publication result) noexcept {
  if (result == pool_publication::closed) {
    receiver.set_stopped();
    return;
  }

  try {
    if (result == pool_publication::full)
      throw std::runtime_error("parallel scheduler queue is full");

    throw std::runtime_error("parallel scheduler publication is busy");
  } catch (...) {
    receiver.set_error(std::current_exception());
  }
}

struct schedule_node : hosted_parallel_work {
  schedule_node(scratch_memory memory, receiver_proxy &receiver) noexcept
      : hosted_parallel_work{run}, receiver(receiver), memory(memory) {}
  schedule_node(schedule_node &&) = delete;

  void destroy() noexcept {
    const auto storage = memory;

    std::destroy_at(this);

    storage.release(alignof(schedule_node));
  }

  static void run(hosted_parallel_work &work, void *agent) noexcept {
    const wait_assist_scope assist({agent, hosted_parallel_access::help_or_arm,
                                    hosted_parallel_access::disarm});

    auto &node = static_cast<schedule_node &>(work);

    auto &receiver = node.receiver;

    const bool stop = stopped(stop_token(receiver));

    node.destroy();

    detail::complete(receiver, stop);
  }

  receiver_proxy &receiver;
  scratch_memory memory;
};

struct bulk_state;

struct bulk_helper : hosted_parallel_work {
  explicit bulk_helper(bulk_state &owner) noexcept
      : hosted_parallel_work{run}, state(owner) {}
  bulk_helper(bulk_helper &&) = delete;

  static void run(hosted_parallel_work &work, void *agent) noexcept;
  bulk_state &state;
};

struct bulk_state : hosted_parallel_work {
  using native_pool = ::sched_flow::native_detail::fixed_thread_pool;

  bulk_state(scratch_memory memory, native_pool &pool,
             bulk_item_receiver_proxy &receiver, bulk_plan plan,
             bool chunked) noexcept
      : hosted_parallel_work{coordinate}, pool(pool), receiver(receiver),
        plan(plan), memory(memory), chunked(chunked) {}
  bulk_state(bulk_state &&) = delete;

  static constexpr auto alignment() noexcept -> std::size_t {
    return std::max(alignof(bulk_state), alignof(bulk_helper));
  }

  static constexpr auto helper_offset() noexcept -> std::size_t {
    return ceil_div(sizeof(bulk_state), alignof(bulk_helper)) *
           alignof(bulk_helper);
  }

  auto helper_address(std::size_t index) const noexcept -> bulk_helper * {
    return reinterpret_cast<bulk_helper *>(memory.address + helper_offset() +
                                           index * sizeof(bulk_helper));
  }

  void destroy() noexcept {
    for (std::size_t i = 0; i + 1 < plan.participants; ++i)
      std::destroy_at(std::launder(helper_address(i)));

    const auto storage = memory;

    std::destroy_at(this);

    storage.release(alignment());
  }

  static void coordinate(hosted_parallel_work &work, void *agent) noexcept {
    const wait_assist_scope assist({agent, hosted_parallel_access::help_or_arm,
                                    hosted_parallel_access::disarm});

    auto &state = static_cast<bulk_state &>(work);

    const auto token = stop_token(state.receiver);
    for (std::size_t i = 0; i + 1 < state.plan.participants && !stopped(token);
         ++i) {
      auto &helper = *std::launder(state.helper_address(i));
      state.remaining.fetch_add(1, std::memory_order_relaxed);

      if (hosted_parallel_access::publish(state.pool, helper) !=
          pool_publication::accepted) {
        state.remaining.fetch_sub(1, std::memory_order_acq_rel);
      }
    }

    state.run_ranges(token);
    state.retire();
  }

  void run_ranges(const std::optional<inplace_stop_token> &token) noexcept {
    if (plan.participants == 1) {
      if (plan.size != 0 && !stopped(token))
        execute(0, plan.size, token);

      return;
    }

    auto begin = next.load(std::memory_order_relaxed);
    while (begin != plan.size && !stopped(token)) {
      const auto end = plan.end_from(begin);
      if (next.compare_exchange_weak(begin, end, std::memory_order_relaxed)) {
        execute(begin, end, token);
        begin = end;
      }
    }
  }

  void retire() noexcept {
    // The coordinator owns a credit throughout publication. The last RMW
    // acquires all earlier releases, including every completed execute.
    if (remaining.fetch_sub(1, std::memory_order_acq_rel) != 1)
      return;

    auto &target = receiver;

    const bool stop = stopped(stop_token(target));

    destroy();

    detail::complete(target, stop);
  }

  void execute(std::size_t begin, std::size_t end,
               const std::optional<inplace_stop_token> &token) noexcept {
    if (chunked) {
      receiver.execute(begin, end);
    } else {
      for (auto i = begin; i != end && !stopped(token); ++i)
        receiver.execute(i, i + 1);
    }
  }

  native_pool &pool;
  bulk_item_receiver_proxy &receiver;
  bulk_plan plan;
  scratch_memory memory;
  std::atomic<std::size_t> next{0};
  std::atomic<std::size_t> remaining{1};
  bool chunked;
};

void bulk_helper::run(hosted_parallel_work &work, void *agent) noexcept {
  const wait_assist_scope assist({agent, hosted_parallel_access::help_or_arm,
                                  hosted_parallel_access::disarm});

  auto &state = static_cast<bulk_helper &>(work).state;

  state.run_ranges(stop_token(state.receiver));
  state.retire();
}

auto create_bulk(std::span<std::byte> storage, bulk_state::native_pool &pool,
                 bulk_item_receiver_proxy &receiver, bulk_plan plan,
                 bool chunked) -> bulk_state * {
  const auto helpers = plan.participants - 1;

  constexpr auto offset = bulk_state::helper_offset();
  if (helpers >
      (std::numeric_limits<std::size_t>::max() - offset) / sizeof(bulk_helper))
    throw std::bad_array_new_length();

  auto memory = acquire_scratch(storage, offset + helpers * sizeof(bulk_helper),
                                bulk_state::alignment());

  auto *state =
      std::construct_at(reinterpret_cast<bulk_state *>(memory.address), memory,
                        pool, receiver, plan, chunked);
  for (std::size_t i = 0; i != helpers; ++i)
    std::construct_at(state->helper_address(i), *state);

  return state;
}

template <class Node>
void submit(::sched_flow::native_detail::fixed_thread_pool &pool,
            receiver_proxy &receiver, auto prepare) noexcept {
  if (stopped(stop_token(receiver))) {
    receiver.set_stopped();
    return;
  }

  Node *node;
  try {
    node = prepare();
  } catch (...) {
    receiver.set_error(std::current_exception());
    return;
  }

  const auto result = hosted_parallel_access::publish(pool, *node);
  if (result == pool_publication::accepted)
    return;

  node->destroy();
  reject(receiver, result);
}

} // namespace

parallel_pool::parallel_pool(std::size_t width, std::size_t capacity,
                             bulk_tuning tuning)
    : pool_(width, capacity), bulk_width_(std::min(width, capacity)),
      tuning_(tuning) {}

void parallel_pool::schedule(receiver_proxy &receiver,
                             std::span<std::byte> storage) noexcept {
  submit<schedule_node>(pool_, receiver, [&] {
    auto memory =
        acquire_scratch(storage, sizeof(schedule_node), alignof(schedule_node));

    return std::construct_at(reinterpret_cast<schedule_node *>(memory.address),
                             memory, receiver);
  });
}

void parallel_pool::schedule_bulk(std::size_t size, bulk_proxy &receiver,
                                  std::span<std::byte> storage,
                                  bool chunked) noexcept {
  submit<bulk_state>(pool_, receiver, [&] {
    return create_bulk(storage, pool_, receiver,
                       plan_bulk(size, bulk_width_, tuning_), chunked);
  });
}

void parallel_pool::schedule_bulk_chunked(
    std::size_t size, bulk_proxy &receiver,
    std::span<std::byte> storage) noexcept {
  schedule_bulk(size, receiver, storage, true);
}

void parallel_pool::schedule_bulk_unchunked(
    std::size_t size, bulk_proxy &receiver,
    std::span<std::byte> storage) noexcept {
  schedule_bulk(size, receiver, storage, false);
}

} // namespace flow::execution::detail
