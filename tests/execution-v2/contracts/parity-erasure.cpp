#include "bounded-support.hpp"
#include <memory_resource>
#include <string_view>
namespace {
using namespace test_support;
using item = decltype(ex::just(0));
using terminal =
    ex::completion_signatures<ex::set_value_t(), ex::set_stopped_t(),
                              ex::set_error_t(
                                  ex::consumption_error<std::exception_ptr>),
                              ex::set_error_t(ex::consumption_error<int>)>;
using erased = ex::any_sequence_of<ex::item_types<item>, terminal>;
static_assert(std::move_constructible<erased> &&
              !std::copy_constructible<erased>);
struct alignas(128) large {
  using sequence_sender_concept = ex::sequence_sender_tag;
  template <class> using item_types_for = ex::item_types<item>;
  std::unique_ptr<int> data;
  template <class R> auto subscribe(R r) && {
    return ex::subscribe(ex::sequence_one(ex::just(*data)), std::move(r));
  }
};
struct receiver {
  using receiver_concept = ex::receiver_tag;
  int *value;
  auto set_next(item s) {
    return ex::then(std::move(s), [p = value](int n) noexcept { *p += n; });
  }
  void set_value() && noexcept { ++*value; }
  void set_error(auto &&) && noexcept { *value = -1; }
  void set_stopped() && noexcept { *value = -2; }
};
struct key : ex::forwarding_query_t {};
struct throwing_key : ex::forwarding_query_t {
  throwing_key() noexcept = default;
  throwing_key(const throwing_key &) noexcept = default;
  throwing_key(throwing_key &&) { throw 29; }
};
struct key_environment {
  int query(const throwing_key &) const noexcept { return 1; }
};
static_assert(
    !std::constructible_from<ex::sequence_env<ex::prop<throwing_key, int>>,
                             const key_environment &>);
using projection =
    ex::sequence_env<ex::prop<key, int>,
                     ex::prop<ex::get_stop_token_t, std::stop_token>>;
using projected =
    ex::any_sequence_of<ex::item_types<item>, terminal, projection>;
struct configured : receiver {
  std::stop_token token;
  auto get_env() const noexcept {
    return ex::env{ex::prop{key{}, 37}, ex::prop{ex::get_stop_token, token},
                   ex::prop{ex::get_scheduler, ex::inline_scheduler{}}};
  }
};
static_assert(!ex::sequence_sender_to<projected, receiver>);
static_assert(ex::sequence_sender_to<projected, configured>);
static_assert(!std::invocable<ex::get_scheduler_t, projection>);
struct reads_key {
  using sequence_sender_concept = ex::sequence_sender_tag;
  template <class> using item_types_for = ex::item_types<item>;
  template <class R> auto subscribe(R r) && {
    auto value = ex::get_env(r).query(key{});
    return ex::subscribe(ex::sequence_one(ex::just(value)), std::move(r));
  }
};
bool projected_queries() {
  std::stop_source stop;

  int result{};
  auto run = [&] {
    auto op = ex::subscribe(projected(reads_key{}),
                            configured{{&result}, stop.get_token()});
    ex::start(op);
  };
  run();

  if (result != 38)
    return false;

  stop.request_stop();

  run();

  return result == -2;
}
struct fail : receiver {
  auto set_next(item) { return ex::just_error(47); }
  template <class T> void set_error(T e) && noexcept {
    if constexpr (std::same_as<T, ex::consumption_error<int>>)
      *value = e.cause;
    else
      *value = -1;
  }
};
} // namespace
int main(int argc, char **argv) {
  if (argc != 2 || std::string_view(argv[1]) != "P1-10")
    return 2;

  int n{};
  try {
    erased failed(large{std::make_unique<int>(1)},
                  std::pmr::polymorphic_allocator<std::byte>{
                      std::pmr::null_memory_resource()});

    return 1;
  } catch (const std::bad_alloc &) {
  }
  {
    auto owner = erased(large{std::make_unique<int>(6)});
    auto run = ex::subscribe(std::move(owner), receiver{&n});
    ex::start(run);

    if (n != 7)
      return 1;

    n = 0;
  }
  {
    auto unused =
        ex::subscribe(erased(ex::sequence_one(ex::just(8))), receiver{&n});
    (void)unused;
  }

  if (n)
    return 1;

  erased source(ex::iterate(std::vector{1, 2, 3}));
  auto op = ex::subscribe(std::move(source), receiver{&n});
  ex::start(op);

  if (n != 7)
    return 1;

  auto error = ex::subscribe(erased(ex::sequence_one(ex::just(7))), fail{{&n}});
  ex::start(error);

  return n != 47 || !projected_queries();
}
