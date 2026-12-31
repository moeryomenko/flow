#include <flow/execution/hosted.hpp>

#include <concepts>
#include <optional>
#include <thread>
#include <tuple>
#include <utility>

namespace ex = flow::execution;

template <class Tag, class Attributes>
concept has_completion_scheduler = requires(const Attributes &attrs) {
  ex::get_completion_scheduler<Tag>(attrs, ex::env<>{});
};

template <class Tag, class Attributes, class... E>
concept has_completion_domain = requires(const Attributes &attrs, E &&...e) {
  ex::get_completion_domain<Tag>(attrs, static_cast<E &&>(e)...);
};

template <class Q, class... E>
constexpr bool rejects_domain_fallback =
    !has_completion_domain<ex::set_error_t, Q, E...> &&
    !has_completion_domain<ex::set_stopped_t, Q, E...>;

template <class Scheduler> bool exercise(const Scheduler &scheduler) {
  static_assert(ex::scheduler<Scheduler>);

  using Sender = decltype(ex::schedule(scheduler));

  using Attributes = ex::env_of_t<Sender>;

  static_assert(ex::sender<Sender>);

  static_assert(rejects_domain_fallback<Scheduler>);

  static_assert(rejects_domain_fallback<Attributes>);

  static_assert(rejects_domain_fallback<Scheduler, ex::env<>>);

  static_assert(rejects_domain_fallback<Attributes, ex::env<>>);

  static_assert(rejects_domain_fallback<Scheduler, ex::env<>, ex::env<>>);

  static_assert(rejects_domain_fallback<Attributes, ex::env<>, ex::env<>>);

  static_assert(
      std::same_as<decltype(ex::get_completion_domain<ex::set_value_t>(
                       scheduler, ex::env<>{})),
                   ex::default_domain>);

  static_assert(
      std::same_as<decltype(ex::get_completion_domain<>(
                       ex::get_env(ex::schedule(scheduler)), ex::env<>{})),
                   ex::default_domain>);

  static_assert(!has_completion_scheduler<ex::set_error_t, Scheduler>);

  static_assert(!has_completion_scheduler<ex::set_stopped_t, Scheduler>);

  static_assert(!has_completion_scheduler<ex::set_error_t, Attributes>);
  if (ex::get_completion_scheduler<ex::set_value_t>(
          ex::get_env(ex::schedule(scheduler)), ex::env<>{}) != scheduler)
    return false;

  static_assert(!has_completion_scheduler<ex::set_stopped_t, Attributes>);

  // The native fabric makes a single publication attempt and can be busy.
  for (int attempt = 0; attempt != 128; ++attempt) {
    try {
      const auto caller = std::this_thread::get_id();
      auto result = ex::sync_wait(ex::schedule(scheduler) |
                                  ex::then([]() noexcept { return 42; }));

      static_assert(
          std::same_as<decltype(result), std::optional<std::tuple<int>>>);

      auto started = ex::sync_wait(
          ex::starts_on(scheduler, ex::just()) |
          ex::then([]() noexcept { return std::this_thread::get_id(); }));

      return result && std::get<0>(*result) == 42 && started &&
             std::get<0>(*started) != caller;
    } catch (ex::fixed_pool_error error) {
      if (error != ex::fixed_pool_error::busy) {
        return false;
      }

      std::this_thread::yield();
    }
  }

  return false;
}

template <class Outer, class Inner>
bool nested_wait(const Outer &outer, const Inner &inner) {
  for (int attempt = 0; attempt != 128; ++attempt) {
    try {
      auto result = ex::sync_wait(ex::schedule(outer) | ex::then([&] {
                                    auto nested = ex::sync_wait(
                                        ex::schedule(inner) |
                                        ex::then([]() noexcept { return 42; }));

                                    return nested && std::get<0>(*nested) == 42;
                                  }));

      return result && std::get<0>(*result);
    } catch (ex::fixed_pool_error error) {
      if (error != ex::fixed_pool_error::busy) {
        return false;
      }

      std::this_thread::yield();
    }
  }

  return false;
}

bool vector_environment(const ex::task_pool_scheduler &task,
                        const ex::vector_scheduler &vector) {
  const auto task_only = ex::prop{ex::get_scheduler, task};
  const auto current = ex::prop{ex::get_scheduler, vector};

  static_assert(ex::forwarding_query(ex::get_vector_scheduler));

  static_assert(!std::invocable<ex::get_vector_scheduler_t, ex::env<>>);

  static_assert(
      !std::invocable<ex::get_vector_scheduler_t, decltype(task_only)>);

  static_assert(noexcept(ex::get_vector_scheduler(current)));

  static_assert(std::same_as<decltype(ex::get_vector_scheduler(current)),
                             ex::vector_scheduler>);

  ex::fixed_thread_pool other(1, 1);
  const auto selected = other.get_vector_scheduler();
  const auto property = ex::prop{ex::get_vector_scheduler, selected};
  const auto override_env = ex::env{current, property};
  auto inherited = ex::sync_wait(ex::read_env(ex::get_vector_scheduler) |
                                 ex::write_env(current));
  auto queries = ex::when_all(ex::read_env(ex::get_scheduler),
                              ex::read_env(ex::get_vector_scheduler)) |
                 ex::write_env(ex::env{task_only, property});
  auto result = ex::sync_wait(std::move(queries));

  return inherited && std::get<0>(*inherited) == vector &&
         ex::get_vector_scheduler(override_env) == selected &&
         selected != vector && result && std::get<0>(*result) == task &&
         std::get<1>(*result) == selected;
}

int main() {
  ex::fixed_thread_pool pool(1, 1, ex::fixed_pool_placement::portable);
  auto task = pool.get_scheduler();
  auto vector = pool.get_vector_scheduler();

  static_assert(!std::same_as<decltype(task), decltype(vector)>);

  auto unsupported = ex::register_kernel(vector, {});
  if (unsupported ||
      unsupported.error() != flow::cpu::kernel_error::unsupported)
    return 2;

  using Dispatch = decltype(ex::dispatch(vector, *unsupported, {}));

  using Attributes = ex::env_of_t<Dispatch>;

  static_assert(ex::sender_in<Dispatch, ex::env<>>);

  static_assert(has_completion_scheduler<ex::set_value_t, Attributes>);

  static_assert(!has_completion_scheduler<ex::set_error_t, Attributes>);

  static_assert(!has_completion_scheduler<ex::set_stopped_t, Attributes>);

  static_assert(rejects_domain_fallback<Attributes, ex::env<>>);

  return vector_environment(task, vector) && exercise(task) &&
                 exercise(vector) && nested_wait(task, vector) &&
                 nested_wait(vector, task)
             ? 0
             : 1;
}
