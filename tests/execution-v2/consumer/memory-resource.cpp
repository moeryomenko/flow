#include <flow/execution/memory.hpp>

#include <memory>
#include <stop_token>
#include <tuple>

namespace ex = flow::execution;
namespace memory = flow::memory;

int main() {
  const auto original = std::make_shared<memory::system_resource>();

  const auto selected = std::make_shared<memory::system_resource>();

  std::stop_source stop;
  auto base = ex::env{
      ex::prop{ex::get_stop_token, stop.get_token()},
      ex::prop{ex::get_allocator, memory::retained_allocator<int>{original}}};
  auto overlay = ex::with_memory_resource(base, selected);
  auto queries = ex::when_all(ex::read_env(ex::get_memory_resource),
                              ex::read_env(ex::get_allocator)) |
                 ex::write_env(overlay);

  auto result = ex::sync_wait(std::move(queries));

  auto token =
      ex::sync_wait(ex::read_env(ex::get_stop_token) | ex::write_env(overlay));
  if (!result || std::get<0>(*result) != selected ||
      std::get<1>(*result).handle() != selected || !token ||
      std::get<0>(*token) != stop.get_token()) {
    return 1;
  }

  ex::inline_scheduler scheduler;
  auto source = ex::schedule_with_resource(scheduler, selected);
  auto attributes = ex::get_env(source);

  auto scheduler_env = ex::prop{ex::get_scheduler, scheduler};
  if (ex::get_memory_resource(attributes) != selected ||
      ex::get_allocator(attributes).handle() != selected ||
      ex::get_scheduler_allocator(attributes).handle() != selected ||
      ex::get_completion_scheduler<ex::set_value_t>(
          attributes, scheduler_env) != scheduler) {
    return 2;
  }

  auto completed =
      ex::sync_wait(source | ex::then([]() noexcept { return 42; }));

  return completed && std::get<0>(*completed) == 42 ? 0 : 3;
}
