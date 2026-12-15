#include <sched-flow/detail/execution/parallel-backend.hpp>

#include <algorithm>
#include <thread>
#include <utility>

namespace sched_flow::v2::execution::parallel_scheduler_replacement {

namespace {

template <class F>
void launch(receiver_proxy &receiver, F &&function) noexcept {
  std::thread worker;
  try {
    worker = std::thread(std::forward<F>(function));
  } catch (...) {
    receiver.set_error(std::current_exception());
    return;
  }

  worker.detach();
}

bool stop_requested(const receiver_proxy &receiver) noexcept {
  const auto token = receiver.try_query<inplace_stop_token>(get_stop_token);
  return token && token->stop_requested();
}

void finish(receiver_proxy &receiver) noexcept {
  if (stop_requested(receiver)) {
    receiver.set_stopped();
  } else {
    receiver.set_value();
  }
}

class thread_backend final : public parallel_scheduler_backend {
public:
  void schedule(receiver_proxy &receiver,
                std::span<std::byte>) noexcept override {
    launch(receiver, [&receiver] noexcept { finish(receiver); });
  }

  void schedule_bulk_chunked(std::size_t size,
                             bulk_item_receiver_proxy &receiver,
                             std::span<std::byte>) noexcept override {
    run_bulk(size, 4, receiver);
  }

  void schedule_bulk_unchunked(std::size_t size,
                               bulk_item_receiver_proxy &receiver,
                               std::span<std::byte>) noexcept override {
    run_bulk(size, 1, receiver);
  }

private:
  static void run_bulk(std::size_t size, std::size_t stride,
                       bulk_item_receiver_proxy &receiver) noexcept {
    launch(receiver, [size, stride, &receiver] noexcept {
      for (std::size_t begin = 0; begin < size;) {
        if (stop_requested(receiver)) {
          receiver.set_stopped();
          return;
        }

        const auto end = begin + std::min(stride, size - begin);
        receiver.execute(begin, end);
        begin = end;
      }

      finish(receiver);
    });
  }
};

} // namespace

auto query_parallel_scheduler_backend()
    -> std::shared_ptr<parallel_scheduler_backend> {
  using Backend = std::shared_ptr<parallel_scheduler_backend>;

  alignas(Backend) static std::byte storage[sizeof(Backend)];
  // Keep the default backend available to other static objects during teardown.
  static const auto *backend = std::construct_at(
      reinterpret_cast<Backend *>(storage), std::make_shared<thread_backend>());

  return *backend;
}

} // namespace sched_flow::v2::execution::parallel_scheduler_replacement
