#include "vector-test.hpp"

#include <boost/ut.hpp>
#include <flow/execution/hosted.hpp>

#ifdef TEST_NATIVE_CPU_GATE
#include "../native-gates.hpp"
#endif

#include <array>
#include <atomic>
#include <concepts>
#include <memory>
#include <memory_resource>
#include <optional>
#include <semaphore>
#include <span>
#include <stop_token>
#include <thread>
#include <tuple>
#include <utility>

namespace {
namespace ex = flow::execution;
namespace cpu = flow::cpu;
namespace mem = flow::memory;
using namespace boost::ut;
using handle = cpu::kernel_handle;
using bindings = cpu::kernel_bindings;
using direct = decltype(ex::dispatch_on_vector(std::declval<handle>(), {}));
using closure = decltype(ex::dispatch_on_vector(std::declval<handle>()));
using pipe_work = decltype(ex::just(bindings{}) | std::declval<closure>());
using env = ex::prop<ex::get_vector_scheduler_t, ex::vector_scheduler>;
using fallback = ex::prop<ex::get_scheduler_t, ex::vector_scheduler>;
using task = ex::prop<ex::get_scheduler_t, ex::task_pool_scheduler>;
using start_only = ex::prop<ex::get_start_scheduler_t, ex::vector_scheduler>;
struct throwing : fallback {
  using fallback::query;
  ex::vector_scheduler query(ex::get_vector_scheduler_t) const;
};
struct wrong : fallback {
  using fallback::query;
  int query(ex::get_vector_scheduler_t) const noexcept;
};
using native = decltype(ex::dispatch(std::declval<ex::vector_scheduler>(),
                                     std::declval<handle>(), {}));
static_assert(ex::dependent_sender<direct>);
static_assert(ex::dependent_sender<pipe_work>);
static_assert(std::same_as<ex::completion_signatures_of_t<direct, env>,
                           ex::completion_signatures_of_t<native, env>>);
static_assert(std::same_as<ex::completion_signatures_of_t<pipe_work, env>,
                           ex::completion_signatures_of_t<native, env>>);
static_assert(ex::sender_in<direct, fallback> &&
              ex::sender_in<pipe_work, fallback>);
static_assert(!ex::sender_in<direct, task> &&
              !ex::sender_in<pipe_work, start_only>);
static_assert(!ex::sender_in<direct, throwing> &&
              !ex::sender_in<direct, wrong>);
static_assert(
    !ex::sender_in<decltype(ex::just() | std::declval<closure>()), env>);
static_assert(
    !ex::sender_in<decltype(ex::just(1) | std::declval<closure>()), env>);
static_assert(
    !ex::sender_in<decltype(ex::just(bindings{}, 1) | std::declval<closure>()),
                   env>);
static_assert(std::same_as<
              ex::completion_signatures_of_t<
                  decltype(ex::just_error(7) | std::declval<closure>()), task>,
              ex::completion_signatures<ex::set_error_t(int)>>);
static_assert(std::same_as<
              ex::completion_signatures_of_t<
                  decltype(ex::just_stopped() | std::declval<closure>()), task>,
              ex::completion_signatures<ex::set_stopped_t()>>);
template <class S, class T, class... E>
concept publishes = requires(const S &s, const E &...e) {
  ex::get_completion_scheduler<T>(ex::get_env(s), e...);
};
static_assert(!publishes<direct, ex::set_value_t> &&
              !publishes<pipe_work, ex::set_value_t>);
static_assert(!publishes<direct, ex::set_error_t, env> &&
              !publishes<pipe_work, ex::set_stopped_t, env>);
template <class... Sigs> struct options_sender {
  using sender_concept = ex::sender_tag;
  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    return ex::completion_signatures<Sigs...>{};
  }
};
using reference_source = options_sender<ex::set_value_t(bindings &),
                                        ex::set_value_t(const bindings &)>;
using mixed_source =
    options_sender<ex::set_value_t(bindings), ex::set_value_t(int)>;
static_assert(
    ex::sender_in<decltype(reference_source{} | std::declval<closure>()), env>);
static_assert(
    !ex::sender_in<decltype(mixed_source{} | std::declval<closure>()), env>);

struct rewrite : ex::default_domain {
  template <class E>
  static direct transform_sender(ex::start_t, direct input, const E &) {
    return input;
  }
};
using redirected = ex::env<env, ex::prop<ex::get_domain_t, rewrite>>;
static_assert(!publishes<direct, ex::set_value_t, redirected>);
static_assert(!publishes<pipe_work, ex::set_value_t, redirected>);

// The predecessor's completion domain depends on the receiver projection.
// Rebuilding only the parent of an already selected overlay misses it.
struct conditional_source : options_sender<ex::set_value_t(bindings)> {
  struct attrs {
    template <class E>
      requires(sizeof(E) == sizeof(void *))
    rewrite query(ex::get_completion_domain_t<ex::set_value_t>,
                  const E &) const noexcept {
      return {};
    }
  };
  attrs get_env() const noexcept { return {}; }
};
using conditional_pipe =
    decltype(conditional_source{} | std::declval<closure>());
using vector_properties = ex::env<env, task, start_only>;
static_assert(ex::sender_in<conditional_pipe, vector_properties> &&
              ex::sender_in<conditional_pipe, const vector_properties &>);
static_assert(!publishes<conditional_pipe, ex::set_value_t, vector_properties>);

void portable() {
  ex::fixed_thread_pool one{1, 2}, two{1, 2};
  auto a = one.get_vector_scheduler(), b = two.get_vector_scheduler();
  auto properties = ex::env{ex::prop{ex::get_scheduler, a},
                            ex::prop{ex::get_vector_scheduler, b}};
  expect(ex::get_vector_scheduler(properties) == b);
  expect(ex::get_vector_scheduler(ex::prop{ex::get_scheduler, a}) == a);
}

template <class S, class E>
void fails(S &&source, E environment, cpu::dispatch_error expected) {
  try {
    ex::sync_wait(ex::write_env(std::forward<S>(source), environment));
    expect(false);
  } catch (cpu::dispatch_error error) {
    expect(error == expected);
  }
}

struct allocation_counter : std::pmr::memory_resource {
  unsigned calls{};
  void *do_allocate(std::size_t n, std::size_t alignment) override {
    ++calls;
    return std::pmr::new_delete_resource()->allocate(n, alignment);
  }
  void do_deallocate(void *p, std::size_t n, std::size_t alignment) override {
    std::pmr::new_delete_resource()->deallocate(p, n, alignment);
  }
  bool do_is_equal(const std::pmr::memory_resource &r) const noexcept override {
    return this == &r;
  }
};

struct outcome {
  std::binary_semaphore done{0};
  std::binary_semaphore *hold{};
  unsigned calls{};
  bool value{};
  bool stopped{};
  bool setup_busy{};
  std::thread::id delivery;
  std::optional<cpu::dispatch_error> error;
  void *owner{};
  void (*destroy)(void *) noexcept {};
};

struct sink {
  using receiver_concept = ex::receiver_tag;
  outcome *result;
  ex::vector_scheduler ves;
  ex::inplace_stop_token token{};
  std::pmr::memory_resource *resource = std::pmr::get_default_resource();
  auto get_env() const noexcept {
    return ex::env{
        ex::prop{ex::get_vector_scheduler, ves},
        ex::prop{ex::get_stop_token, token},
        ex::prop{ex::get_allocator,
                 std::pmr::polymorphic_allocator<std::byte>{resource}}};
  }
  void notify() noexcept {
    auto *r = result;
    auto *hold = r->value ? r->hold : nullptr;
    ++r->calls;
    if (r->destroy)
      r->destroy(r->owner);
    r->done.release();
    if (hold)
      hold->acquire();
  }
  void set_value() && noexcept {
    result->delivery = std::this_thread::get_id();
    result->value = true;
    notify();
  }
  void set_error(cpu::dispatch_error error) && noexcept {
    result->error = error;
    notify();
  }
  void set_error(ex::fixed_pool_error error) && noexcept {
    result->setup_busy = error == ex::fixed_pool_error::busy;
    notify();
  }
  void set_stopped() && noexcept {
    result->stopped = true;
    notify();
  }
};
template <class Factory> struct from_factory {
  Factory make;
  operator std::invoke_result_t<Factory>() { return make(); }
};

void admission(ex::fixed_thread_pool &pool, const direct &source) {
  auto ves = pool.get_vector_scheduler();
  allocation_counter counter;
  outcome unused;
  {
    auto never = ex::connect(source, sink{&unused, ves, {}, &counter});
    static_assert(!std::move_constructible<decltype(never)>);
  }
  expect(unused.calls == 0U && counter.calls == 0U);
  using operation = ex::connect_result_t<direct, sink>;
  static_assert(sizeof(operation) ==
                sizeof(ex::connect_result_t<native, sink>));
  using plain = decltype(ex::let_value(
      ex::just(bindings{}), std::declval<ex::detail::vector_factory>()));
  static_assert(sizeof(ex::connect_result_t<pipe_work, sink>) ==
                sizeof(ex::connect_result_t<plain, sink>));
  std::optional<operation> owner;
  outcome self;
  self.owner = &owner;
  self.destroy = [](void *p) noexcept {
    static_cast<decltype(owner) *>(p)->reset();
  };
  owner.emplace(from_factory{[&] {
    return ex::connect(direct(source), sink{&self, ves, {}, &counter});
  }});
#ifdef TEST_NATIVE_CPU_GATE
  execution_test::cpu_publications observed;
#endif
  auto launched =
      vector_test::submit(pool, ex::then(ex::just(), [&]() noexcept {
#ifdef TEST_NATIVE_CPU_GATE
                            execution_test::watch_cpu_publications(&observed);
#endif
                            ex::start(*owner);
#ifdef TEST_NATIVE_CPU_GATE
                            execution_test::watch_cpu_publications(nullptr);
#endif
                          }));
  expect(bool(launched) >> fatal);
  self.done.acquire();
  expect(!owner.has_value() && self.calls == 1U && self.value &&
         counter.calls == 0U);

  std::binary_semaphore permit{0};
  outcome active;
  active.hold = &permit;
  // The previous terminal signal can precede worker retirement. Only
  // retry a busy scheduler while setting up the worker barrier. Every
  // dispatch under test must make exactly one attempt.
  auto occupy = [&] {
    return ex::connect(ex::schedule(pool.get_scheduler()), sink{&active, ves});
  };
  std::optional<decltype(occupy())> block;
  for (int setup = 0; setup != 128; ++setup) {
    active.setup_busy = false;
    block.emplace(from_factory{occupy});
    ex::start(*block);
    active.done.acquire();
    if (!active.setup_busy)
      break;
    std::this_thread::yield();
  }
  expect(active.value >> fatal);
  expect(self.delivery == active.delivery &&
         self.delivery != std::this_thread::get_id());
#ifdef TEST_NATIVE_CPU_GATE
  expect(observed.attempts == 1U && observed.fabric != nullptr);
  if (observed.fabric) {
    outcome busy;
    auto rejected = ex::connect(source, sink{&busy, ves});
    execution_test::cpu_publications attempts;
    {
      execution_test::cpu_gate gate(observed.fabric);
      std::jthread submit([&] {
        execution_test::watch_cpu_publications(&attempts);
        ex::start(rejected);
        execution_test::watch_cpu_publications(nullptr);
      });
    }
    expect(busy.calls == 1U && busy.error == cpu::dispatch_error::busy &&
           attempts.attempts == 1U);
  }
#endif
  ex::inplace_stop_source stop;
  outcome queued, full;
  auto first = ex::connect(source, sink{&queued, ves, stop.get_token()});
  auto second = ex::connect(source, sink{&full, ves});
  ex::start(first);
  ex::start(second);
  expect(queued.calls == 0U && full.calls == 1U &&
         full.error == cpu::dispatch_error::queue_full);
  stop.request_stop();
  permit.release();
  pool.finish();
  pool.join();
  expect(queued.calls == 1U && (queued.stopped || queued.value));
}

void affine() {
  ex::fixed_thread_pool pool{1, 1, ex::fixed_pool_placement::pinned_vector};
  ex::fixed_thread_pool other{1, 2};
  auto ves = pool.get_vector_scheduler();
  auto foreign = other.get_vector_scheduler();
  auto task_scheduler = other.get_scheduler();
  auto e = ex::env{ex::prop{ex::get_scheduler, task_scheduler},
                   ex::prop{ex::get_vector_scheduler, ves}};
  auto kernel = ex::register_kernel(ves, {});
  expect(bool(kernel) >> fatal);
  std::array<float, 4> data{3, -4, 0, 0};
  mem::root_account account;
  expect(bool(account.configure(sizeof(data), 1, 1)) >> fatal);
  mem::unit_slot slot(account);
  mem::reserve_request request{&slot, std::as_writable_bytes(std::span{data}),
                               sizeof(data), alignof(float)};
  mem::reservation reserved;
  expect(bool(account.try_reserve(std::span{&request, 1},
                                  std::span{&reserved, 1})) >>
         fatal);
  {
    auto lease = reserved.materialize();
    auto in = mem::const_buffer_lease::slice(lease, 0, 2 * sizeof(float));
    auto out = lease.slice(2 * sizeof(float), 2 * sizeof(float),
                           mem::access_mode::read_write);
    expect(bool(in && out) >> fatal);
    bindings args{*in, *out};
    cpu::dispatch_options options{2, -1};
    auto source = ex::dispatch_on_vector(*kernel, args, options);
    auto get = ex::get_completion_scheduler<ex::set_value_t>;
    expect(get(ex::get_env(source), e) == ves);
    auto alternate = ex::prop{ex::get_vector_scheduler, foreign};
    expect(get(ex::get_env(source), alternate) == foreign);
    expect(get(ex::get_env(ex::write_env(source, e)), alternate) == ves);
    expect(data[2] == 0.F);
    fails(source, alternate, cpu::dispatch_error::wrong_pool);
    fails(ex::dispatch_on_vector(*kernel, {}), e,
          cpu::dispatch_error::invalid_bindings);
    expect(data[2] == 0.F);
    auto result = vector_test::submit(
        pool, source | ex::let_value([] {
                return ex::when_all(ex::read_env(ex::get_start_scheduler),
                                    ex::read_env(ex::get_scheduler));
              }) | ex::write_env(e));
    expect(result && std::get<0>(*result) == ves &&
           std::get<1>(*result) == task_scheduler);
    expect(data[2] == 5.F && data[3] == -9.F);
    const auto reference = data;
    data[2] = 0;
    auto dispatch = ex::dispatch_on_vector(*kernel, options);
    auto via_let = ex::just(args) | dispatch | ex::let_value([] {
                     return ex::read_env(ex::get_start_scheduler);
                   });
    auto start =
        vector_test::submit(pool, std::move(via_let) | ex::write_env(e));
    expect(start && std::get<0>(*start) == ves);
    expect(data == reference);
    data[2] = 0;
    auto pipeline = dispatch | ex::then([] { return 42; });
    auto work = ex::just(args) | pipeline | ex::select<0>;
    expect(get(ex::get_env(work), e) == ves);
    auto done = vector_test::submit(
        pool,
        std::move(work) | ex::write_env(ex::prop{ex::get_scheduler, ves}));
    expect(done && std::get<0>(*done) == 42);
    expect(data == reference);
    data[2] = 0;
    expect(bool(
        vector_test::submit(pool, ex::dispatch(ves, *kernel, args, options))));
    expect(data == reference);
    data[2] = 0;
    expect(bool(ex::sync_wait(ex::just_stopped() | dispatch |
                              ex::upon_stopped([] {}))));
    auto bypass = ex::sync_wait(ex::just_error(8) | dispatch |
                                ex::upon_error([](int v) { return v; }));
    expect(bypass && std::get<0>(*bypass) == 8);
    ex::inplace_stop_source stop;
    stop.request_stop();
    expect(!ex::sync_wait(
        source | ex::write_env(ex::env{
                     e, ex::prop{ex::get_stop_token, stop.get_token()}})));
    expect(data[2] == 0.F);
    auto held = account.try_usage();
    expect(held && held->retained == sizeof(data));
    admission(pool, source);
    expect(!ex::sync_wait(source | ex::write_env(e)));
  }
  auto final = account.try_usage();
  expect(final && final->retained == 0U && final->reserved == 0U);
  std::puts("W affine dispatched");
}
} // namespace

int main(int argc, char **argv) {
  if (argc == 3) {
    if (std::string_view(argv[1]) == "--hardware")
      return vector_test::hardware(
          argv[2], [] { "W3-W8 native vector dispatch"_test = affine; });
  }
  if (argc != 1)
    return 2;
  "W1-W2 vector environment"_test = portable;
}
