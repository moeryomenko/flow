#include <sched-flow/v2/execution.hpp>

#include <array>
#include <concepts>
#include <exception>
#include <memory>
#include <memory_resource>
#include <stop_token>
#include <string>
#include <system_error>
#include <thread>
#include <tuple>
#include <utility>
#include <variant>

namespace {

namespace ex = sched_flow::v2::execution;
namespace self = sched_flow::v2::this_thread;

struct number_query : ex::forwarding_query_t {
  template <class E>
    requires requires(const E &environment, number_query query) {
      environment.query(query);
    }
  constexpr decltype(auto) operator()(const E &environment) const
      noexcept(noexcept(environment.query(*this))) {
    return environment.query(*this);
  }
};

enum class disposition { value, stopped, error };

template <class R> struct choice_operation {
  using operation_state_concept = ex::operation_state_tag;

  disposition outcome;
  R receiver;

  void start() & noexcept {
    switch (outcome) {
    case disposition::value:
      ex::set_value(std::move(receiver), 42);

      return;
    case disposition::stopped:
      ex::set_stopped(std::move(receiver));

      return;
    case disposition::error:
      ex::set_error(std::move(receiver),
                    std::make_error_code(std::errc::invalid_argument));

      return;
    }
  }
};

struct choice {
  using sender_concept = ex::sender_tag;

  disposition outcome;

  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    return ex::completion_signatures<ex::set_value_t(int), ex::set_stopped_t(),
                                     ex::set_error_t(std::error_code)>{};
  }

  template <class R> auto connect(R receiver) const noexcept {
    return choice_operation<R>{outcome, std::move(receiver)};
  }
};

template <class R> struct alternatives_operation {
  using operation_state_concept = ex::operation_state_tag;
  bool use_pair;
  R receiver;

  void start() & noexcept {
    if (use_pair) {
      ex::set_value(std::move(receiver), 20, 22);
    } else {
      ex::set_value(std::move(receiver), 42);
    }
  }
};

struct alternatives {
  using sender_concept = ex::sender_tag;

  bool use_pair;

  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    return ex::completion_signatures<ex::set_value_t(int),
                                     ex::set_value_t(int, int)>{};
  }

  template <class R> auto connect(R receiver) const noexcept {
    return alternatives_operation<R>{use_pair, std::move(receiver)};
  }
};

template <class S>
concept accepts_wait =
    requires(S &&source) { self::sync_wait(std::forward<S>(source)); };

template <class F>
concept accepts_let_stopped = requires(F &&function) {
  ex::let_stopped(ex::just(2), std::forward<F>(function));
};

static_assert(accepts_wait<choice>);
static_assert(!accepts_wait<alternatives>);
static_assert(!accepts_wait<decltype(ex::just_stopped())>);
static_assert(
    accepts_let_stopped<decltype([]() noexcept { return ex::just(); })>);
static_assert(
    !accepts_let_stopped<decltype([](int) noexcept { return ex::just(); })>);
static_assert(!ex::sender_in<decltype(ex::read_env(number_query{}))>);
static_assert(
    !ex::sender_in<decltype(ex::read_env(number_query{})), ex::env<>>);

struct custom_wait_domain {
  template <class S>
  std::optional<std::tuple<int>> apply_sender(self::sync_wait_t, S &&) const {
    return std::tuple{42};
  }
};

struct wait_attributes {
  custom_wait_domain
  query(ex::get_completion_domain_t<ex::set_value_t>) const noexcept {
    return {};
  }
};

struct wait_customized {
  using sender_concept = ex::sender_tag;

  wait_attributes get_env() const noexcept { return {}; }

  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    return ex::completion_signatures<ex::set_value_t(int)>{};
  }
};

struct destruction_receiver {
  using receiver_concept = ex::receiver_tag;

  void *owner;
  void (*destroy)(void *) noexcept;
  int *result;

  void set_value(int value) && noexcept { retire(value); }
  void set_error(int value) && noexcept { retire(value); }
  void set_stopped() && noexcept { retire(-1); }

private:
  void retire(int value) noexcept {
    auto *output = result;
    destroy(owner);

    *output = value;
  }
};

template <class S> bool destroy_on_completion(S &&source, int expected) {
  using Operation = ex::connect_result_t<S, destruction_receiver>;

  std::unique_ptr<Operation> owner;

  int output = 0;
  auto destroy = [](void *address) noexcept {
    static_cast<std::unique_ptr<Operation> *>(address)->reset();
  };
  owner = std::make_unique<Operation>(ex::detail::emplace_operation{[&] {
    return ex::connect(std::forward<S>(source),
                       destruction_receiver{&owner, destroy, &output});
  }});
  if (output != 0) {
    return false;
  }

  ex::start(*owner);

  return !owner && output == expected;
}

bool algorithms() {
  int calls = 0;
  {
    auto unused = ex::just(12) | ex::then([&](int) noexcept {
                    ++calls;
                    return 42;
                  });

    int output = 0;
    auto never = ex::connect(
        std::move(unused),
        destruction_receiver{nullptr, [](void *) noexcept {}, &output});
    static_cast<void>(never);

    if (output != 0 || calls != 0) {
      return false;
    }
  }

  auto lazy = ex::just(std::make_unique<int>(40)) |
              ex::then([&](std::unique_ptr<int> number) noexcept {
                ++calls;
                return *number + 2;
              });

  static_assert(!ex::sender<decltype(lazy) &>);

  if (calls != 0) {
    return false;
  }

  auto lazy_result = self::sync_wait(std::move(lazy));
  if (!lazy_result || std::get<0>(*lazy_result) != 42 || calls != 1) {
    return false;
  }

  auto void_result = self::sync_wait(ex::just() | ex::then([]() noexcept {}));

  static_assert(
      std::same_as<decltype(void_result), std::optional<std::tuple<>>>);

  if (!void_result) {
    return false;
  }

  auto on_error =
      ex::just_error(41) | ex::upon_error([](int v) noexcept { return v + 1; });

  auto on_stopped =
      ex::just_stopped() | ex::upon_stopped([]() noexcept { return 42; });

  auto nested = ex::just(41) | ex::let_value([](int &value) noexcept {
                  return ex::just(value + 1);
                });

  auto nested_error =
      ex::just_error(41) |
      ex::let_error([](int &value) noexcept { return ex::just(value + 1); });

  auto nested_stopped = ex::just_stopped() |
                        ex::let_stopped([]() noexcept { return ex::just(42); });
  auto recovered = ex::just_stopped() | ex::stopped_as_error(41) |
                   ex::upon_error([](int v) noexcept { return v + 1; });

  auto returns_42 = [](auto &work) {
    auto result = self::sync_wait(std::move(work));
    return result && std::get<0>(*result) == 42;
  };

  return returns_42(on_error) && returns_42(on_stopped) && returns_42(nested) &&
         returns_42(nested_error) && returns_42(nested_stopped) &&
         returns_42(recovered) &&
         destroy_on_completion(
             ex::just(42) | ex::then([](int v) noexcept { return v; }), 42) &&
         destroy_on_completion(
             ex::just(42) |
                 ex::let_value([](int &v) noexcept { return ex::just(v); }),
             42) &&
         destroy_on_completion(ex::just_error(19) |
                                   ex::then([](int v) noexcept { return v; }),
                               19) &&
         destroy_on_completion(ex::just_stopped() |
                                   ex::then([](int v) noexcept { return v; }),
                               -1);
}

struct throwing_value {
  int value = 0;
  throwing_value() = default;
  throwing_value(throwing_value &&) noexcept = default;
  throwing_value(const throwing_value &) { throw 29; }
};

struct throwing_connection {
  using sender_concept = ex::sender_tag;

  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    return ex::completion_signatures<ex::set_value_t(int)>{};
  }

  template <class R> auto connect(R) const -> choice_operation<R> { throw 37; }
};

bool errors() {
  auto throwing = ex::just() | ex::then([]() -> int { throw 17; });

  using Throwing = decltype(throwing);

  static_assert(std::same_as<ex::error_types_of_t<Throwing>,
                             std::variant<std::exception_ptr>>);

  try {
    static_cast<void>(self::sync_wait(std::move(throwing)));
    return false;
  } catch (int value) {
    if (value != 17) {
      return false;
    }
  }

  try {
    static_cast<void>(self::sync_wait(choice{disposition::error}));
    return false;
  } catch (const std::system_error &error) {
    if (error.code() != std::errc::invalid_argument) {
      return false;
    }
  }

  try {
    auto nested = ex::just() | ex::let_value([]() noexcept {
                    return throwing_connection{};
                  });
    static_cast<void>(self::sync_wait(std::move(nested)));

    return false;
  } catch (int value) {
    if (value != 37) {
      return false;
    }
  }

  throwing_value data;
  try {
    static_cast<void>(self::sync_wait(
        ex::just() |
        ex::then([&]() noexcept -> const throwing_value & { return data; })));

    return false;
  } catch (int value) {
    return value == 29;
  }
}

struct transient_environment {
  bool *alive;
  int number = 42;

  explicit transient_environment(bool &active) noexcept : alive(&active) {
    *alive = true;
  }
  transient_environment(transient_environment &&) = delete;
  ~transient_environment() { *alive = false; }
};

struct borrowed_number {
  const int &
  operator()(const transient_environment &environment) const noexcept {
    return environment.number;
  }
};

struct transient_receiver {
  using receiver_concept = ex::receiver_tag;
  bool *alive;
  int *result;

  transient_environment get_env() const noexcept {
    return transient_environment(*alive);
  }
  void set_value(const int &value) && noexcept {
    *result = *alive ? value : -1;
  }
};

struct void_read_query {
  void operator()(ex::env<>) const noexcept {}
};

static_assert(
    !ex::sender_in<decltype(ex::read_env(void_read_query{})), ex::env<>>);

bool reads_borrowed_value() {
  bool alive = false;

  int result = 0;
  auto operation = ex::connect(ex::read_env(borrowed_number{}),
                               transient_receiver{&alive, &result});
  ex::start(operation);

  return !alive && result == 42;
}

bool values_and_environments() {
  auto value =
      self::sync_wait(choice{disposition::value} | ex::stopped_as_optional);
  auto stopped =
      self::sync_wait(choice{disposition::stopped} | ex::stopped_as_optional);

  auto variants = self::sync_wait_with_variant(alternatives{true});
  auto single = self::sync_wait_with_variant(alternatives{false});
  auto empty_tuple = self::sync_wait_with_variant(ex::just());

  auto env_value = self::sync_wait(ex::read_env(number_query{}) |
                                   ex::write_env(ex::prop{number_query{}, 42}) |
                                   ex::write_env(ex::prop{number_query{}, 27}));
  auto via_domain = self::sync_wait(wait_customized{});
  auto current_scheduler =
      self::sync_wait(ex::read_env(ex::get_start_scheduler) |
                      ex::then([](auto scheduler) noexcept {
                        return ex::scheduler<decltype(scheduler)>;
                      }));

  std::pmr::monotonic_buffer_resource resource;
  auto allocated =
      self::sync_wait(ex::just(std::pmr::string("capture")) |
                      ex::write_env(ex::prop{
                          ex::get_allocator,
                          std::pmr::polymorphic_allocator<char>(&resource)}));

  return value && std::get<0>(*value) == 42 && stopped &&
         !std::get<0>(*stopped) &&
         !self::sync_wait(choice{disposition::stopped}) && variants &&
         std::get<1>(*variants) == std::tuple{20, 22} && single &&
         std::get<0>(*single) == std::tuple{42} && empty_tuple &&
         std::holds_alternative<std::tuple<>>(*empty_tuple) && env_value &&
         std::get<0>(*env_value) == 42 && via_domain &&
         std::get<0>(*via_domain) == 42 && current_scheduler &&
         std::get<0>(*current_scheduler) && allocated &&
         std::get<0>(*allocated).get_allocator().resource() == &resource &&
         reads_borrowed_value();
}

struct scheduled_receiver {
  using receiver_concept = ex::receiver_tag;

  std::stop_token token;
  ex::run_loop *loop;
  int *outcome;
  std::thread::id *agent;

  auto get_env() const noexcept { return ex::prop{ex::get_stop_token, token}; }

  void set_value() && noexcept { complete(42); }
  void set_stopped() && noexcept { complete(-1); }

  void complete(int value) noexcept {
    *agent = std::this_thread::get_id();
    *outcome = value;
    loop->finish();
  }
};

bool loops() {
  ex::run_loop drain;
  auto scheduler = drain.get_scheduler();

  static_assert(ex::scheduler<decltype(scheduler)>);

  auto leaf = ex::schedule(scheduler);

  static_assert(
      std::same_as<ex::completion_signatures_of_t<decltype(leaf), ex::env<>>,
                   ex::completion_signatures<ex::set_value_t()>>);

  using Stoppable = decltype(ex::prop{ex::get_stop_token, std::stop_token{}});

  static_assert(
      std::same_as<
          ex::completion_signatures_of_t<decltype(leaf), Stoppable>,
          ex::completion_signatures<ex::set_value_t(), ex::set_stopped_t()>>);

  struct sequence_receiver {
    using receiver_concept = ex::receiver_tag;
    std::array<int, 3> *order;
    std::size_t *next;
    int value;
    void (*during)(void *) noexcept = nullptr;
    void *context = nullptr;
    void set_value() && noexcept {
      (*order)[(*next)++] = value;

      if (during != nullptr) {
        during(context);
      }
    }
  };

  std::array<int, 3> order{};

  std::size_t next = 0;
  auto third = ex::connect(leaf, sequence_receiver{&order, &next, 3});
  auto second = ex::connect(leaf, sequence_receiver{&order, &next, 2});

  auto enqueue_third = [](void *incoming) noexcept {
    ex::start(*static_cast<decltype(third) *>(incoming));
  };
  auto first = ex::connect(
      leaf, sequence_receiver{&order, &next, 1, enqueue_third, &third});
  ex::start(first);
  ex::start(second);

  drain.finish();
  drain.run();

  if (order != std::array{1, 2, 3}) {
    return false;
  }

  ex::run_loop loop;

  std::stop_source stop;

  int outcome = 0;

  std::thread::id agent;
  auto queued = ex::connect(
      ex::schedule(loop.get_scheduler()),
      scheduled_receiver{stop.get_token(), &loop, &outcome, &agent});
  ex::start(queued);

  stop.request_stop();

  std::thread driver([&] { loop.run(); });
  const auto driver_id = driver.get_id();
  driver.join();

  if (outcome != -1 || agent != driver_id ||
      agent == std::this_thread::get_id()) {
    return false;
  }

  ex::run_loop unstoppable_loop;

  outcome = 0;
  auto unstoppable = ex::connect(
      ex::schedule(unstoppable_loop.get_scheduler()) | ex::unstoppable,
      scheduled_receiver{stop.get_token(), &unstoppable_loop, &outcome,
                         &agent});
  ex::start(unstoppable);

  unstoppable_loop.run();

  return outcome == 42 && agent == std::this_thread::get_id() &&
         ex::get_completion_scheduler<ex::set_value_t>(ex::get_env(leaf)) ==
             scheduler;
}

} // namespace

int main() {
  return algorithms() && errors() && values_and_environments() && loops() ? 0
                                                                          : 1;
}
