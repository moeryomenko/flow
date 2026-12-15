#include <sched-flow/v2/execution.hpp>

#include <array>
#include <barrier>
#include <cstddef>
#include <cstdlib>
#include <exception>
#include <memory>
#include <mutex>
#include <span>
#include <stop_token>
#include <string_view>
#include <thread>
#include <utility>

namespace ex = sched_flow::v2::execution;
namespace replacement = ex::parallel_scheduler_replacement;

namespace {

struct backend final : replacement::parallel_scheduler_backend {
  struct submission {
    replacement::receiver_proxy *receiver = nullptr;
    std::span<std::byte> storage;
  };

  std::mutex mutex;
  std::array<submission, 2> pending;
  bool supported_query = false;
  bool fail_inline = false;
  unsigned calls = 0;

  void schedule(replacement::receiver_proxy &receiver,
                std::span<std::byte> storage) noexcept override {
    if (fail_inline) {
      receiver.set_error(std::make_exception_ptr(42));
      return;
    }

    const std::lock_guard lock(mutex);

    ++calls;
    if (storage.empty() || calls > pending.size()) {
      std::terminate();
    }

    storage.front() = std::byte{0x5a};
    supported_query =
        receiver.try_query<ex::inplace_stop_token>(ex::get_stop_token)
            .has_value() &&
        !receiver.try_query<int>(ex::get_stop_token).has_value();
    pending[calls - 1] = {&receiver, storage};
  }

  void schedule_bulk_chunked(std::size_t n,
                             replacement::bulk_item_receiver_proxy &receiver,
                             std::span<std::byte>) noexcept override {
    if (n != 0) {
      receiver.execute(0, n);
    }

    receiver.set_value();
  }

  void schedule_bulk_unchunked(std::size_t n,
                               replacement::bulk_item_receiver_proxy &receiver,
                               std::span<std::byte>) noexcept override {
    for (std::size_t i = 0; i != n; ++i) {
      receiver.execute(i, i + 1);
    }

    receiver.set_value();
  }

  void drive() noexcept {
    for (auto packet : std::exchange(pending, {})) {
      if (packet.receiver == nullptr) {
        continue;
      }

      if (packet.storage.front() != std::byte{0x5a}) {
        std::terminate();
      }

      if (packet.receiver->try_query<ex::inplace_stop_token>(ex::get_stop_token)
              ->stop_requested()) {
        packet.receiver->set_stopped();
      } else {
        packet.receiver->set_value();
      }
    }
  }
};

std::weak_ptr<backend> current;
std::mutex replacement_mutex;
bool no_backend = false;

template <class Sch, class... E>
concept has_error_scheduler =
    requires(const Sch &scheduler, E &&...environments) {
      ex::get_completion_scheduler<ex::set_error_t>(
          scheduler, std::forward<E>(environments)...);
    };

using attributes = ex::env_of_t<ex::schedule_result_t<ex::parallel_scheduler>>;
static_assert(!has_error_scheduler<ex::parallel_scheduler> &&
              !has_error_scheduler<attributes>);
static_assert(has_error_scheduler<ex::parallel_scheduler, ex::env<>> &&
              has_error_scheduler<attributes, ex::env<>>);

struct outcome {
  unsigned count = 0;
  unsigned channel = 0;
  std::thread::id agent;
  void *owner = nullptr;
  void (*retire)(void *) noexcept = nullptr;
};

struct receiver {
  using receiver_concept = ex::receiver_tag;
  outcome *result;
  std::stop_token token;

  auto get_env() const noexcept { return ex::prop{ex::get_stop_token, token}; }
  void set_value() && noexcept { finish(1); }
  void set_error(std::exception_ptr) && noexcept { finish(2); }
  void set_stopped() && noexcept { finish(3); }

  void finish(unsigned channel) noexcept {
    ++result->count;
    result->channel = channel;
    result->agent = std::this_thread::get_id();
    result->retire(result->owner);
  }
};

bool submit(unsigned expected) {
  std::stop_source stop;

  outcome result;

  using Sender = ex::schedule_result_t<ex::parallel_scheduler>;

  using Operation = ex::connect_result_t<Sender, receiver>;

  auto operation =
      std::make_unique<Operation>(ex::detail::emplace_operation{[&] {
        return ex::connect(ex::schedule(ex::get_parallel_scheduler()),
                           receiver{&result, stop.get_token()});
      }});
  result.owner = &operation;
  result.retire = [](void *storage) noexcept {
    static_cast<std::unique_ptr<Operation> *>(storage)->reset();
  };

  const auto before_start = current.lock();
  if (!before_start || before_start->calls != 0) {
    return false;
  }

  before_start->fail_inline = expected == 2;

  ex::start(*operation);
  if (expected == 2) {
    return !operation && result.count == 1 && result.channel == expected &&
           result.agent == std::this_thread::get_id();
  }
  if (expected == 3) {
    stop.request_stop();
  }

  std::thread driver([&] { current.lock()->drive(); });
  const auto agent = driver.get_id();
  driver.join();

  return !operation && before_start->supported_query &&
         before_start->calls == 1 && result.count == 1 &&
         result.channel == expected && result.agent == agent;
}

bool concurrent_submissions() {
  using Sender = ex::schedule_result_t<ex::parallel_scheduler>;

  using Operation = ex::connect_result_t<Sender, receiver>;

  std::array<std::unique_ptr<Operation>, 2> owners;

  std::array<outcome, 2> results;

  std::barrier gate(2);
  auto submit = [&](std::size_t index) {
    auto &result = results[index];
    result.owner = &owners[index];
    result.retire = [](void *storage) noexcept {
      static_cast<std::unique_ptr<Operation> *>(storage)->reset();
    };
    owners[index] =
        std::make_unique<Operation>(ex::detail::emplace_operation{[&] {
          return ex::connect(ex::schedule(ex::get_parallel_scheduler()),
                             receiver{&result, {}});
        }});

    gate.arrive_and_wait();

    ex::start(*owners[index]);
  };
  std::thread first(submit, 0);
  std::thread second(submit, 1);

  first.join();

  second.join();

  auto shared = current.lock();
  if (!shared || shared->calls != 2 || !shared->supported_query) {
    return false;
  }

  shared->drive();

  return !owners[0] && !owners[1] && results[0].count == 1 &&
         results[1].count == 1 && results[0].channel == 1 &&
         results[1].channel == 1;
}

} // namespace

auto replacement::query_parallel_scheduler_backend()
    -> std::shared_ptr<parallel_scheduler_backend> {
  const std::lock_guard lock(replacement_mutex);

  if (no_backend) {
    return {};
  }

  if (auto existing = current.lock()) {
    return existing;
  }

  auto created = std::make_shared<backend>();
  current = created;

  return created;
}

int main(int argc, char **argv) {
  if (argc == 2 && std::string_view(argv[1]) == "missing") {
    std::set_terminate([] { std::_Exit(EXIT_SUCCESS); });
    no_backend = true;

    static_cast<void>(ex::get_parallel_scheduler());
    return EXIT_FAILURE;
  }
  {
    auto scheduler = ex::get_parallel_scheduler();
    auto attributes = ex::get_env(ex::schedule(scheduler));
    if (ex::get_completion_scheduler<ex::set_error_t>(scheduler, ex::env<>{}) !=
            scheduler ||
        ex::get_completion_scheduler<ex::set_error_t>(
            attributes, ex::env<>{}) != scheduler) {
      return EXIT_FAILURE;
    }
  }
  return submit(1) && current.expired() && submit(2) && current.expired() &&
                 submit(3) && current.expired() && concurrent_submissions() &&
                 current.expired()
             ? 0
             : 1;
}
