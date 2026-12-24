#include "parallel-replacement-scenarios.hpp"
#include <flow/execution.hpp>

#include <array>
#include <atomic>
#include <barrier>
#include <concepts>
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
#include <variant>

namespace ex = flow::execution;
namespace th = flow::execution;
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
  bool stop_inline = false;
  unsigned calls = 0;
  unsigned bulk_calls = 0;

  void schedule(replacement::receiver_proxy &receiver,
                std::span<std::byte> storage) noexcept override {
    if (fail_inline) {
      receiver.set_error(std::make_exception_ptr(42));
      return;
    }

    if (stop_inline) {
      receiver.set_stopped();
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
                             std::span<std::byte> storage) noexcept override {
    bulk(n, receiver, storage, [&](std::size_t begin, std::size_t end) {
      receiver.execute(begin, end);
    });
  }

  void schedule_bulk_unchunked(std::size_t n,
                               replacement::bulk_item_receiver_proxy &receiver,
                               std::span<std::byte> storage) noexcept override {
    bulk(n, receiver, storage, [&](std::size_t begin, std::size_t end) {
      for (auto i = begin; i != end; ++i)
        receiver.execute(i, i + 1);
    });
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

private:
  void bulk(std::size_t size, replacement::bulk_item_receiver_proxy &receiver,
            std::span<std::byte> storage, auto range) noexcept {
    ++bulk_calls;

    if (storage.size() < 2)
      std::terminate();

    storage.front() = std::byte{0x5a};
    storage.back() = std::byte{0xa5};

    try {
      if (size > 1) {
        const auto middle = size / 2;
        std::jthread peer([&] { range(middle, size); });
        range(0, middle);
      } else if (size == 1) {
        range(0, size);
      }
    } catch (...) {
      receiver.set_error(std::current_exception());
      return;
    }

    if (storage.front() != std::byte{0x5a} || storage.back() != std::byte{0xa5})
      std::terminate();

    receiver.set_value();
  }
};

std::weak_ptr<backend> current;
std::mutex replacement_mutex;
bool no_backend = false;

template <class Tag, class Q, class... E>
concept has_scheduler = requires(Q &&attributes, E &&...environments) {
  ex::get_completion_scheduler<Tag>(std::forward<Q>(attributes),
                                    std::forward<E>(environments)...);
};

template <class Tag, class Q, class... E>
concept has_domain = requires(Q &&attributes, E &&...environments) {
  ex::get_completion_domain<Tag>(std::forward<Q>(attributes),
                                 std::forward<E>(environments)...);
};

using scheduler_type = ex::parallel_scheduler;
using sender_type = ex::schedule_result_t<scheduler_type>;
using attributes = ex::env_of_t<sender_type>;
using plain = ex::env<>;
using stoppable = decltype(ex::prop{ex::get_stop_token, std::stop_token{}});

struct invalid_stop_env {
  int query(ex::get_stop_token_t) const noexcept;
};

template <class Q, class... E>
constexpr bool unknown_affinity = !has_scheduler<ex::set_error_t, Q, E...> &&
                                  !has_scheduler<ex::set_stopped_t, Q, E...> &&
                                  !has_domain<ex::set_error_t, Q, E...> &&
                                  !has_domain<ex::set_stopped_t, Q, E...>;

template <class Q, class... E>
concept parallel_placement =
    unknown_affinity<Q, E...> && requires(Q &&q, E &&...e) {
      {
        ex::get_completion_scheduler<ex::set_value_t>(std::forward<Q>(q),
                                                      std::forward<E>(e)...)
      } noexcept -> std::same_as<scheduler_type>;
      {
        ex::get_completion_domain<ex::set_value_t>(std::forward<Q>(q),
                                                   std::forward<E>(e)...)
      } noexcept -> std::same_as<ex::detail::parallel_domain>;
      {
        ex::get_completion_domain<>(std::forward<Q>(q), std::forward<E>(e)...)
      } noexcept -> std::same_as<ex::detail::parallel_domain>;
    };

template <class... E>
constexpr bool paired_queries =
    parallel_placement<scheduler_type, E...> &&
    parallel_placement<scheduler_type &, E...> &&
    parallel_placement<const scheduler_type &, E...> &&
    parallel_placement<attributes, E...> &&
    parallel_placement<attributes &, E...> &&
    parallel_placement<const attributes &, E...>;

static_assert(paired_queries<>);
static_assert(paired_queries<plain>);
static_assert(
    paired_queries<ex::prop<ex::get_stop_token_t, ex::never_stop_token>>);
static_assert(paired_queries<stoppable>);
static_assert(paired_queries<plain, stoppable>);
static_assert(paired_queries<const plain &, const stoppable &>);
static_assert(!has_scheduler<int, scheduler_type, plain>);
static_assert(!has_domain<int, attributes, plain>);
// Both signature-discovery profiles must identify valid signatures, not
// merely a callable get_completion_signatures returning an internal status.
static_assert(ex::sender_in<sender_type, plain>);
static_assert(ex::sender_in<sender_type, stoppable>);
static_assert(!ex::sender_in<sender_type, invalid_stop_env>);
static_assert(ex::sends_stopped<sender_type, stoppable>);
static_assert(std::same_as<ex::error_types_of_t<sender_type, stoppable>,
                           std::variant<std::exception_ptr>>);

using continued =
    decltype(ex::continues_on(ex::just(), std::declval<scheduler_type>()));
using continued_attributes = ex::env_of_t<continued>;
static_assert(ex::sender_in<continued, stoppable>);
static_assert(ex::sends_stopped<continued, stoppable>);
// continues_on must not propagate the target's false stopped placement.
static_assert(
    !has_scheduler<ex::set_stopped_t, continued_attributes, stoppable>);
static_assert(!has_domain<ex::set_stopped_t, continued_attributes, stoppable>);

using error_transfer = decltype(ex::continues_on(
    ex::just_error(42), std::declval<scheduler_type>()));
static_assert(ex::sender_in<error_transfer, plain>);
static_assert(
    !has_scheduler<ex::set_value_t, ex::env_of_t<error_transfer>, plain>);
static_assert(!has_domain<void, ex::env_of_t<error_transfer>, plain>);

template <class... E>
bool value_queries(const scheduler_type &scheduler, const E &...environments) {
  const auto attrs = ex::get_env(ex::schedule(scheduler));

  static_assert(
      std::same_as<decltype(ex::get_completion_domain<ex::set_value_t>(
                       scheduler, environments...)),
                   ex::detail::parallel_domain>);

  static_assert(std::same_as<decltype(ex::get_completion_domain<>(
                                 attrs, environments...)),
                             ex::detail::parallel_domain>);

  static_assert(noexcept(
      ex::get_completion_scheduler<ex::set_value_t>(attrs, environments...)));

  return ex::get_completion_scheduler<ex::set_value_t>(
             scheduler, environments...) == scheduler &&
         ex::get_completion_scheduler<ex::set_value_t>(
             attrs, environments...) == scheduler;
}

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

bool submit(unsigned expected, bool inline_stop = false) {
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

  before_start->stop_inline = inline_stop;
  if (inline_stop)
    stop.request_stop();

  ex::start(*operation);
  if (expected == 2 || inline_stop) {
    return !operation && result.count == 1 && result.channel == expected &&
           before_start->calls == 0 &&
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

template <class S, class... E>
concept has_value_scheduler = requires(const S &source, E &&...environments) {
  ex::get_completion_scheduler<ex::set_value_t>(
      ex::get_env(source), std::forward<E>(environments)...);
};

bool recovery_after_rejection() {
  const auto scheduler = ex::get_parallel_scheduler();

  const auto state = current.lock();
  state->fail_inline = true;

  outcome result;

  result.retire = [](void *) noexcept {};

  auto recovered = ex::schedule(scheduler) |
                   ex::upon_error([](std::exception_ptr) noexcept {});

  static_assert(ex::sender_in<decltype(recovered), ex::env<>>);

  static_assert(ex::sender_in<decltype(recovered), ex::env_of_t<receiver>>);

  static_assert(!has_value_scheduler<decltype(recovered)>);

  static_assert(!has_value_scheduler<decltype(recovered), ex::env<>>);

  static_assert(!has_domain<ex::set_value_t, ex::env_of_t<decltype(recovered)>,
                            ex::env<>>);

  auto operation = ex::connect(std::move(recovered), receiver{&result, {}});
  ex::start(operation);

  return result.count == 1 && result.channel == 1 &&
         result.agent == std::this_thread::get_id();
}

struct caller_domain : ex::default_domain {};
struct error_domain : ex::default_domain {};

struct recovery_receiver : receiver {
  auto get_env() const noexcept {
    return ex::env{ex::prop{ex::get_start_scheduler, ex::inline_scheduler{}},
                   ex::prop{ex::get_domain, caller_domain{}},
                   ex::prop{ex::get_stop_token, token}};
  }
};

template <bool Stop> bool let_rejection_environment() {
  const auto scheduler = ex::get_parallel_scheduler();

  auto state = current.lock();
  state->fail_inline = !Stop;
  state->stop_inline = Stop;

  outcome result;
  result.retire = [](void *) noexcept {};
  bool caller_scheduler = false;

  bool caller_domain_retained = false;
  auto inspect = [&](auto &...) noexcept {
    return ex::read_env(ex::get_start_scheduler) |
           ex::then([&](auto start) noexcept {
             caller_scheduler =
                 std::same_as<decltype(start), ex::inline_scheduler>;
           }) |
           ex::let_value([&]() noexcept {
             return ex::read_env(ex::get_domain) |
                    ex::then([&](auto domain) noexcept {
                      caller_domain_retained =
                          std::same_as<decltype(domain), caller_domain>;
                    });
           });
  };
  auto source = [&] {
    if constexpr (Stop)
      return ex::let_stopped(ex::schedule(scheduler), inspect);
    else
      return ex::let_error(ex::schedule(scheduler), inspect);
  }();

  static_assert(
      ex::sender_in<decltype(source), ex::env_of_t<recovery_receiver>>);

  auto op = ex::connect(std::move(source), recovery_receiver{{&result, {}}});
  ex::start(op);

  return caller_scheduler && caller_domain_retained && result.count == 1 &&
         result.channel == 1 && result.agent == std::this_thread::get_id();
}

struct domain_error_source {
  using sender_concept = ex::sender_tag;

  struct attributes {
    error_domain
    query(ex::get_completion_domain_t<ex::set_error_t>) const noexcept {
      return {};
    }
  };

  attributes get_env() const noexcept { return {}; }

  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    return ex::completion_signatures<ex::set_error_t(int)>{};
  }

  template <class R> auto connect(R receiver) const {
    return ex::connect(ex::just_error(42), std::move(receiver));
  }
};

bool explicit_error_domain_overlay() {
  bool selected = false;

  outcome result;

  result.retire = [](void *) noexcept {};

  auto source = ex::let_error(domain_error_source{}, [&](int &) noexcept {
    return ex::read_env(ex::get_domain) | ex::then([&](auto domain) noexcept {
             selected = std::same_as<decltype(domain), error_domain>;
           });
  });

  static_assert(
      !has_scheduler<ex::set_error_t, ex::env_of_t<domain_error_source>,
                     ex::env_of_t<recovery_receiver>>);

  static_assert(
      ex::sender_in<decltype(source), ex::env_of_t<recovery_receiver>>);

  auto op = ex::connect(std::move(source), recovery_receiver{{&result, {}}});
  ex::start(op);

  return selected && result.count == 1 && result.channel == 1;
}

bool continued_value() {
  auto scheduler = ex::get_parallel_scheduler();

  auto state = current.lock();

  outcome result;

  result.retire = [](void *) noexcept {};

  auto source = ex::continues_on(ex::just(), scheduler);

  static_assert(ex::sender_in<decltype(source), ex::env_of_t<receiver>>);

  auto op = ex::connect(std::move(source), receiver{&result, {}});
  ex::start(op);

  if (state->calls != 1 || result.count != 0)
    return false;

  std::thread driver([&] { state->drive(); });
  const auto driver_id = driver.get_id();
  driver.join();

  return result.count == 1 && result.channel == 1 && result.agent == driver_id;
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

struct selected_sender {
  using sender_concept = ex::sender_tag;
  ex::parallel_scheduler scheduler;
  unsigned result;

  struct attributes {
    ex::parallel_scheduler scheduler;

    auto query(ex::get_completion_scheduler_t<ex::set_value_t>,
               const auto &) const noexcept {
      return scheduler;
    }
  };

  attributes get_env() const noexcept { return {scheduler}; }

  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    return ex::completion_signatures<ex::set_value_t(), ex::set_error_t(int),
                                     ex::set_stopped_t()>{};
  }

  template <class R> struct operation {
    using operation_state_concept = ex::operation_state_tag;
    R receiver;
    unsigned result;

    void start() & noexcept {
      if (result == 0)
        ex::set_value(std::move(receiver));
      else if (result == 1)
        ex::set_error(std::move(receiver), 42);
      else
        ex::set_stopped(std::move(receiver));
    }
  };

  template <class R> auto connect(R receiver) const {
    return operation<R>{std::move(receiver), result};
  }
};

bool bulk_dispatch() {
  auto scheduler = ex::get_parallel_scheduler();

  auto state = current.lock();
  current.reset();

  auto other = ex::get_parallel_scheduler();
  if (scheduler == other)
    return false;

  std::array<std::atomic<unsigned>, 7> counts{};
  auto visitor = [&](int index) noexcept { ++counts[index]; };
  auto bulk = [&](unsigned result) {
    return ex::bulk_unchunked(selected_sender{scheduler, result},
                              std::execution::par, 7, visitor);
  };

  static_assert(ex::sender_in<decltype(bulk(0)), ex::env<>>);

  static_assert(ex::sender_in<decltype(bulk(0)), ex::detail::wait_environment>);

  if (!th::sync_wait(bulk(0)) || state->bulk_calls != 1)
    return false;

  for (const auto &count : counts) {
    if (count != 1)
      return false;
  }

  if (th::sync_wait(bulk(2)) || state->bulk_calls != 1)
    return false;
  try {
    static_cast<void>(th::sync_wait(bulk(1)));
  } catch (int error) {
    return error == 42 && state->bulk_calls == 1;
  }

  return false;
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

namespace flow::test::parallel_replacement {

int missing_backend() {
  std::set_terminate([] { std::_Exit(EXIT_SUCCESS); });
  no_backend = true;

  static_cast<void>(ex::get_parallel_scheduler());

  return EXIT_FAILURE;
}

bool retired() noexcept { return current.expired(); }

std::span<const scenario> cases() noexcept {
  static constexpr scenario tests[] = {
      {"backend query with ordinary and stoppable environments",
       [] {
         auto scheduler = ex::get_parallel_scheduler();
         const auto plain_query = value_queries(scheduler);
         const auto ordinary = value_queries(scheduler, plain{});
         const auto stopping = value_queries(
             scheduler, stoppable{ex::get_stop_token, std::stop_token{}});
         const auto combined =
             value_queries(scheduler, plain{},
                           stoppable{ex::get_stop_token, std::stop_token{}});

         return plain_query && ordinary && stopping && combined;
       },
       false},
      {"submit one", [] { return submit(1); }, true},
      {"submit two", [] { return submit(2); }, true},
      {"submit three", [] { return submit(3); }, true},
      {"submit three with explicit environment", [] { return submit(3, true); },
       true},
      {"recover after rejection", recovery_after_rejection, true},
      {"let rejection without environment", let_rejection_environment<false>,
       true},
      {"let rejection with environment", let_rejection_environment<true>, true},
      {"explicit error domain overlay", explicit_error_domain_overlay, false},
      {"continue a value", continued_value, true},
      {"concurrent submissions", concurrent_submissions, true},
      {"bulk dispatch", bulk_dispatch, false},
  };

  return tests;
}
} // namespace flow::test::parallel_replacement
