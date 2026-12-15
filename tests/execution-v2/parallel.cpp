#include <sched-flow/v2/execution.hpp>

#include <array>
#include <chrono>
#include <concepts>
#include <exception>
#include <execution>
#include <semaphore>
#include <thread>
#include <tuple>

namespace {

namespace ex = sched_flow::v2::execution;
namespace th = sched_flow::v2::this_thread;
using namespace std::chrono_literals;

static_assert(ex::scheduler<ex::parallel_scheduler>);

bool wait_at_exit = false;
struct late_consumer {
  ~late_consumer() {
    if (wait_at_exit &&
        !th::sync_wait(ex::schedule(ex::get_parallel_scheduler()))) {
      std::terminate();
    }
  }
};
late_consumer after_main;

struct environment_qualified_sender {
  using sender_concept = ex::sender_tag;
  ex::parallel_scheduler scheduler;

  struct attributes {
    ex::parallel_scheduler scheduler;

    ex::parallel_scheduler
    query(ex::get_completion_scheduler_t<ex::set_value_t>,
          const auto &) const noexcept {
      return scheduler;
    }
  };

  attributes get_env() const noexcept { return {scheduler}; }

  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    return ex::completion_signatures<ex::set_value_t(),
                                     ex::set_error_t(std::exception_ptr),
                                     ex::set_error_t(int)>{};
  }

  template <class R> auto connect(R receiver) const {
    return ex::connect(ex::schedule(scheduler) | ex::stopped_as_error(19),
                       std::move(receiver));
  }
};

bool independent_agents(const ex::parallel_scheduler &scheduler) {
  std::binary_semaphore first_on_agent(0);

  std::binary_semaphore release_first(0);
  auto first = ex::schedule(scheduler) | ex::then([&]() noexcept {
                 first_on_agent.release();

                 return release_first.try_acquire_for(3s)
                            ? std::this_thread::get_id()
                            : std::thread::id{};
               });
  auto second = ex::schedule(scheduler) | ex::then([&]() noexcept {
                  const bool ready = first_on_agent.try_acquire_for(3s);

                  release_first.release();

                  return ready ? std::this_thread::get_id() : std::thread::id{};
                });

  const auto origin = std::this_thread::get_id();

  const auto result =
      th::sync_wait(ex::when_all(std::move(first), std::move(second)));

  return result && std::get<0>(*result) != std::thread::id{} &&
         std::get<1>(*result) != std::thread::id{} &&
         std::get<0>(*result) != origin && std::get<1>(*result) != origin &&
         std::get<0>(*result) != std::get<1>(*result);
}

bool partitions(const ex::parallel_scheduler &scheduler) {
  constexpr std::array<int, 7> expected{1, 1, 1, 1, 1, 1, 1};

  auto source = ex::schedule(scheduler) |
                ex::then([]() noexcept { return std::array<int, 7>{}; });
  const auto no_throw =
      ex::bulk_chunked(ex::schedule(scheduler), std::execution::par, 2,
                       [](int, int) noexcept {});

  static_assert(
      noexcept(ex::transform_sender(std::move(no_throw), ex::env<>{})));

  const auto stopped_as_error =
      ex::schedule(scheduler) | ex::stopped_as_error(19) |
      ex::bulk_chunked(std::execution::par, 2, [](int, int) noexcept {});

  using Omitted = ex::completion_signatures_of_t<decltype(stopped_as_error)>;

  using Supplied =
      ex::completion_signatures_of_t<decltype(stopped_as_error), ex::env<>>;

  static_assert(
      std::same_as<ex::detail::merge_signatures<Omitted, Supplied>, Omitted>);

  static_assert(ex::sends_stopped<decltype(stopped_as_error), ex::env<>>);

  unsigned chunks = 0;

  auto result = th::sync_wait(
      source | ex::bulk_chunked(std::execution::par, 7,
                                [&](int begin, int end, auto &counts) noexcept {
                                  ++chunks;

                                  for (auto index = begin; index < end;
                                       ++index) {
                                    ++counts[index];
                                  }
                                }));
  if (!result || std::get<0>(*result) != expected || chunks != 2) {
    return false;
  }

  auto unchunked = th::sync_wait(
      source | ex::bulk_unchunked(
                   std::execution::par_unseq, 7,
                   [](int index, auto &counts) noexcept { ++counts[index]; }));
  auto indexed =
      th::sync_wait(source | ex::bulk(std::execution::seq, 7,
                                      [](int index, auto &counts) noexcept {
                                        ++counts[index];
                                      }));
  auto zero = th::sync_wait(
      source |
      ex::bulk_chunked(std::execution::par, 0,
                       [&chunks](int, int, auto &) noexcept { ++chunks; }));

  return unchunked && std::get<0>(*unchunked) == expected && indexed &&
         std::get<0>(*indexed) == expected && zero && chunks == 2;
}

bool bulk_error(const ex::parallel_scheduler &scheduler) {
  try {
    static_cast<void>(
        th::sync_wait(ex::schedule(scheduler) |
                      ex::bulk_unchunked(std::execution::par, 7, [](int index) {
                        if (index == 3) {
                          throw 19;
                        }
                      })));
  } catch (int error) {
    return error == 19;
  }

  return false;
}

bool borrowed_values(const ex::parallel_scheduler &scheduler) {
  int value = 0;
  auto work = ex::schedule(scheduler) |
              ex::then([&]() noexcept -> int & { return value; }) |
              ex::bulk_unchunked(std::execution::par, 7,
                                 [](int, int &datum) noexcept { ++datum; });
  const auto result = th::sync_wait(std::move(work));

  return result && std::get<0>(*result) == 7 && value == 7;
}

bool considers_explicit_environment(const ex::parallel_scheduler &scheduler) {
  unsigned chunks = 0;
  auto work = environment_qualified_sender{scheduler} |
              ex::bulk_chunked(std::execution::par, 7,
                               [&chunks](int, int) noexcept { ++chunks; });

  using Omitted = ex::completion_signatures_of_t<decltype(work)>;

  using Supplied = ex::completion_signatures_of_t<decltype(work), ex::env<>>;

  static_assert(
      std::same_as<ex::detail::merge_signatures<Omitted, Supplied>, Omitted>);

  return th::sync_wait(std::move(work)) && chunks == 2;
}

} // namespace

int main() {
  const auto scheduler = ex::get_parallel_scheduler();

  wait_at_exit = true;

  const auto attributes = ex::get_env(ex::schedule(scheduler));

  return scheduler == ex::get_parallel_scheduler() &&
                 ex::get_forward_progress_guarantee(scheduler) ==
                     ex::forward_progress_guarantee::parallel &&
                 ex::get_completion_scheduler<ex::set_value_t>(attributes) ==
                     scheduler &&
                 independent_agents(scheduler) && partitions(scheduler) &&
                 bulk_error(scheduler) && borrowed_values(scheduler) &&
                 considers_explicit_environment(scheduler)
             ? 0
             : 1;
}
