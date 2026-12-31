#include "consumer/signature-fixtures.hpp"
#include <flow/execution.hpp>

#include <boost/ut.hpp>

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
#include <type_traits>
#include <utility>
#include <variant>

namespace {

namespace ex = flow::execution;
namespace self = flow::execution;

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

// Invalid value counts and domain results are hard errors, checked by the
// installed wait-mandates compiler probes.
static_assert(accepts_wait<choice>);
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

  template <class S>
  std::optional<std::variant<std::tuple<int>>>
  apply_sender(self::sync_wait_with_variant_t, S &&) const {
    return std::variant<std::tuple<int>>{std::in_place_index<0>, 43};
  }
};

struct wrong_wait_domain {
  template <class Tag, class S> int apply_sender(Tag, S &&) const noexcept {
    return 0;
  }
};

template <class Domain> struct wait_attributes {
  wrong_wait_domain
  query(ex::get_completion_domain_t<ex::set_value_t>) const noexcept {
    return {};
  }

  template <class E>
    requires requires(const E &environment) {
      ex::get_delegation_scheduler(environment);
    }
  Domain query(ex::get_completion_domain_t<ex::set_value_t>,
               const E &) const noexcept {
    return {};
  }
};

template <class Domain> struct wait_customized {
  using sender_concept = ex::sender_tag;

  wait_attributes<Domain> get_env() const noexcept { return {}; }

  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    return ex::completion_signatures<ex::set_value_t(int)>{};
  }
};

template <class S>
concept accepts_variant_wait = requires(S &&source) {
  self::sync_wait_with_variant(std::forward<S>(source));
};

static_assert(accepts_wait<wait_customized<custom_wait_domain>>);
static_assert(accepts_variant_wait<wait_customized<custom_wait_domain>>);
static_assert(accepts_wait<decltype(ex::just(42))>);
static_assert(accepts_variant_wait<decltype(ex::just(42))>);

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

  template <class R>
  auto connect(R) const -> ex::connect_result_t<decltype(ex::just(42)), R> {
    throw 37;
  }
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
  auto via_domain = self::sync_wait(wait_customized<custom_wait_domain>{});

  auto variant_domain =
      self::sync_wait_with_variant(wait_customized<custom_wait_domain>{});
  auto variant_stopped =
      self::sync_wait_with_variant(choice{disposition::stopped});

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
         std::get<0>(*via_domain) == 42 && variant_domain &&
         std::get<0>(*variant_domain) == std::tuple{43} && !variant_stopped &&
         current_scheduler && std::get<0>(*current_scheduler) && allocated &&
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
  void set_error(std::exception_ptr) && noexcept { complete(-2); }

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

template <class Query, class S, class... E>
concept has_completion_query = requires(const S &source, E &&...environments) {
  Query{}(ex::get_env(source), std::forward<E>(environments)...);
};

struct mapped_error_source {
  using sender_concept = ex::sender_tag;
  using scheduler = decltype(std::declval<ex::run_loop &>().get_scheduler());
  scheduler resource;

  struct attributes {
    scheduler resource;
    template <class... E>
    scheduler query(ex::get_completion_scheduler_t<ex::set_error_t>,
                    const E &...) const noexcept {
      return resource;
    }
    template <class... E>
    ex::default_domain query(ex::get_completion_domain_t<ex::set_error_t>,
                             const E &...) const noexcept {
      return {};
    }
  };

  attributes get_env() const noexcept { return {resource}; }
  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    return ex::completion_signatures<ex::set_error_t(int)>{};
  }
  template <class R> auto connect(R receiver) const {
    return ex::connect(
        ex::schedule(resource) | ex::unstoppable |
            ex::let_value([]() noexcept { return ex::just_error(42); }),
        std::move(receiver));
  }
};

using mapped_noexcept =
    decltype(mapped_error_source{
                 std::declval<mapped_error_source::scheduler>()} |
             ex::upon_error([](int) noexcept { return 1; }));
static_assert(ex::sender_in<mapped_noexcept, ex::env<>>);
static_assert(
    std::same_as<ex::completion_signatures_of_t<mapped_noexcept, ex::env<>>,
                 ex::completion_signatures<ex::set_value_t(int)>>);
static_assert(
    !has_completion_query<ex::get_completion_scheduler_t<ex::set_error_t>,
                          mapped_noexcept, ex::env<>>);
static_assert(
    !has_completion_query<ex::get_completion_domain_t<ex::set_error_t>,
                          mapped_noexcept, ex::env<>>);

using mapped_throwing =
    decltype(mapped_error_source{
                 std::declval<mapped_error_source::scheduler>()} |
             ex::upon_error([](int) -> int { throw 42; }));
static_assert(ex::sender_in<mapped_throwing, ex::env<>>);
static_assert(std::same_as<
              ex::completion_signatures_of_t<mapped_throwing, ex::env<>>,
              ex::completion_signatures<ex::set_value_t(int),
                                        ex::set_error_t(std::exception_ptr)>>);
static_assert(
    has_completion_query<ex::get_completion_scheduler_t<ex::set_error_t>,
                         mapped_throwing, ex::env<>>);
static_assert(has_completion_query<ex::get_completion_domain_t<ex::set_error_t>,
                                   mapped_throwing, ex::env<>>);

using error_scheduler_query = ex::get_completion_scheduler_t<ex::set_error_t>;
using error_domain_query = ex::get_completion_domain_t<ex::set_error_t>;
using stop_environment =
    decltype(ex::prop{ex::get_stop_token, std::stop_token{}});
using never_stop_environment =
    decltype(ex::prop{ex::get_stop_token, ex::never_stop_token{}});

template <class S, class... E> consteval bool mapped_queries() {
  return has_completion_query<error_scheduler_query, S, E...> &&
         has_completion_query<error_domain_query, S, E...>;
}

template <class S> consteval bool mapped_matrix() {
  return mapped_queries<S>() && mapped_queries<S, ex::env<>>() &&
         mapped_queries<S, stop_environment>() &&
         mapped_queries<S, never_stop_environment>() &&
         mapped_queries<S, const ex::env<> &, stop_environment &>();
}

template <class Query, class S> consteval bool absent_matrix() {
  return !has_completion_query<Query, S> &&
         !has_completion_query<Query, S, ex::env<>> &&
         !has_completion_query<Query, S, stop_environment> &&
         !has_completion_query<Query, S, never_stop_environment> &&
         !has_completion_query<Query, S, const ex::env<> &, stop_environment &>;
}

template <class S> consteval bool valid_mapped_categories() {
  return ex::sender_in<S &&> && ex::sender_in<S &> &&
         ex::sender_in<const S &&> && ex::sender_in<const S &> &&
         ex::sender_in<S &&, ex::env<>> && ex::sender_in<S &, ex::env<>> &&
         ex::sender_in<const S &&, ex::env<>> &&
         ex::sender_in<const S &, ex::env<>>;
}
static_assert(valid_mapped_categories<mapped_noexcept>());
static_assert(valid_mapped_categories<mapped_throwing>());

template <class S, class Expected> consteval bool mapped_category_signatures() {
  return std::same_as<ex::completion_signatures_of_t<S &&>, Expected> &&
         std::same_as<ex::completion_signatures_of_t<S &>, Expected> &&
         std::same_as<ex::completion_signatures_of_t<const S &&>, Expected> &&
         std::same_as<ex::completion_signatures_of_t<const S &>, Expected> &&
         std::same_as<ex::completion_signatures_of_t<S &&, ex::env<>>,
                      Expected> &&
         std::same_as<ex::completion_signatures_of_t<S &, ex::env<>>,
                      Expected> &&
         std::same_as<ex::completion_signatures_of_t<const S &&, ex::env<>>,
                      Expected> &&
         std::same_as<ex::completion_signatures_of_t<const S &, ex::env<>>,
                      Expected>;
}
static_assert(
    mapped_category_signatures<
        mapped_noexcept, ex::completion_signatures<ex::set_value_t(int)>>());
static_assert(
    mapped_category_signatures<
        mapped_throwing,
        ex::completion_signatures<ex::set_value_t(int),
                                  ex::set_error_t(std::exception_ptr)>>());
static_assert(absent_matrix<error_scheduler_query, mapped_noexcept>());
static_assert(absent_matrix<error_domain_query, mapped_noexcept>());
static_assert(absent_matrix<error_scheduler_query, mapped_noexcept &>());
static_assert(absent_matrix<error_domain_query, mapped_noexcept &>());
static_assert(absent_matrix<error_scheduler_query, const mapped_noexcept &&>());
static_assert(absent_matrix<error_domain_query, const mapped_noexcept &&>());
static_assert(absent_matrix<error_scheduler_query, const mapped_noexcept &>());
static_assert(absent_matrix<error_domain_query, const mapped_noexcept &>());
static_assert(mapped_matrix<mapped_throwing>());
static_assert(mapped_matrix<mapped_throwing &>());
static_assert(mapped_matrix<const mapped_throwing &&>());
static_assert(mapped_matrix<const mapped_throwing &>());
static_assert(!mapped_queries<mapped_noexcept>());
static_assert(!mapped_queries<mapped_noexcept, stop_environment>());
static_assert(!mapped_queries<mapped_noexcept, never_stop_environment>());
static_assert(
    !mapped_queries<mapped_noexcept, const ex::env<> &, stop_environment &>());

struct multi_error_source : mapped_error_source {
  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    return ex::completion_signatures<ex::set_error_t(int),
                                     ex::set_error_t(long)>{};
  }
};

struct all_nothrow {
  int operator()(int) const noexcept { return 1; }
  int operator()(long) const noexcept { return 1; }
};

struct mixed_throwing {
  int operator()(int) const noexcept { return 1; }
  int operator()(long) const { return 1; }
};

using mapped_multi_nothrow = decltype(std::declval<multi_error_source>() |
                                      ex::upon_error(all_nothrow{}));
using mapped_multi_throwing = decltype(std::declval<multi_error_source>() |
                                       ex::upon_error(mixed_throwing{}));
static_assert(ex::sender_in<mapped_multi_nothrow, ex::env<>>);
static_assert(ex::sender_in<mapped_multi_throwing, ex::env<>>);
static_assert(std::same_as<
              ex::completion_signatures_of_t<mapped_multi_nothrow, ex::env<>>,
              ex::completion_signatures<ex::set_value_t(int)>>);
static_assert(std::same_as<
              ex::completion_signatures_of_t<mapped_multi_throwing, ex::env<>>,
              ex::completion_signatures<ex::set_value_t(int),
                                        ex::set_error_t(std::exception_ptr)>>);
static_assert(!mapped_queries<mapped_multi_nothrow, ex::env<>>());
static_assert(absent_matrix<error_scheduler_query, mapped_multi_nothrow>());
static_assert(absent_matrix<error_domain_query, mapped_multi_nothrow>());
static_assert(mapped_queries<mapped_multi_throwing, ex::env<>>());

struct category_error_source : mapped_error_source {
  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    if constexpr (std::is_lvalue_reference_v<Self>)
      return ex::completion_signatures<ex::set_error_t(int)>{};
    else
      return ex::completion_signatures<ex::set_value_t()>{};
  }
};

using mapped_category = decltype(std::declval<category_error_source>() |
                                 ex::upon_error([](int) { return 1; }));
static_assert(ex::sender_in<mapped_category &, ex::env<>>);
static_assert(ex::sender_in<mapped_category &&, ex::env<>>);
static_assert(!mapped_queries<mapped_category, ex::env<>>());
static_assert(
    !has_completion_query<error_scheduler_query, mapped_category, ex::env<>>);
static_assert(
    !has_completion_query<error_domain_query, mapped_category, ex::env<>>);

struct dependent_error_source : mapped_error_source {
  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    if constexpr (std::is_lvalue_reference_v<Self>)
      return ex::detail::dependent_signatures{};
    else
      return ex::completion_signatures<ex::set_error_t(int)>{};
  }
};

using mapped_dependent = decltype(std::declval<dependent_error_source>() |
                                  ex::upon_error([](int) { return 1; }));
static_assert(ex::sender_in<mapped_dependent &&, ex::env<>>);
static_assert(!ex::sender_in<mapped_dependent &, ex::env<>>);
static_assert(!mapped_queries<mapped_dependent, ex::env<>>());
static_assert(
    !has_completion_query<error_scheduler_query, mapped_dependent, ex::env<>>);
static_assert(
    !has_completion_query<error_domain_query, mapped_dependent, ex::env<>>);

using mapped_invalid = decltype(std::declval<mapped_error_source>() |
                                ex::upon_error([](long *) noexcept {}));
static_assert(ex::sender_in<mapped_error_source, ex::env<>>);
static_assert(!ex::sender_in<mapped_invalid, ex::env<>>);
static_assert(
    !has_completion_query<error_scheduler_query, mapped_invalid, ex::env<>>);
static_assert(
    !has_completion_query<error_domain_query, mapped_invalid, ex::env<>>);

struct domain_only_error_source : mapped_error_source {
  struct attributes {
    template <class... E>
    ex::default_domain query(ex::get_completion_domain_t<ex::set_error_t>,
                             const E &...) const noexcept {
      return {};
    }
  };
  attributes get_env() const noexcept { return {}; }
};

using mapped_domain_only = decltype(std::declval<domain_only_error_source>() |
                                    ex::upon_error([](int) { return 1; }));
static_assert(ex::sender_in<mapped_domain_only, ex::env<>>);
static_assert(
    has_completion_query<error_domain_query, mapped_domain_only, ex::env<>>);
static_assert(!has_completion_query<error_scheduler_query, mapped_domain_only,
                                    ex::env<>>);

struct mapped_error_receiver {
  using receiver_concept = ex::receiver_tag;
  ex::run_loop *loop;
  int *count;
  bool *error;
  std::thread::id *agent;
  void set_value(int) && noexcept { finish(false); }
  void set_stopped() && noexcept { finish(false); }
  void set_error(std::exception_ptr exception) && noexcept {
    try {
      std::rethrow_exception(exception);
    } catch (int value) {
      finish(value == 42);
    } catch (...) {
      finish(false);
    }
  }
  void finish(bool is_error) noexcept {
    ++*count;
    *error = is_error;
    *agent = std::this_thread::get_id();
    loop->finish();
  }
};

bool mapped_error_runtime() {
  ex::run_loop loop;

  ex::run_loop other;

  auto scheduler = loop.get_scheduler();
  auto source = mapped_error_source{scheduler} |
                ex::upon_error([](int) -> int { throw 42; });

  static_assert(
      noexcept(error_scheduler_query{}(ex::get_env(source), ex::env<>{})));

  static_assert(
      noexcept(error_domain_query{}(ex::get_env(source), ex::env<>{})));

  static_assert(std::same_as<decltype(error_scheduler_query{}(
                                 ex::get_env(source), ex::env<>{})),
                             mapped_error_source::scheduler>);

  static_assert(std::same_as<decltype(error_domain_query{}(ex::get_env(source),
                                                           ex::env<>{})),
                             ex::default_domain>);

  if (error_scheduler_query{}(ex::get_env(source), ex::env<>{}) != scheduler ||
      scheduler == other.get_scheduler())
    return false;

  int count = 0;

  bool error = false;

  std::thread::id agent;
  auto op = ex::connect(std::move(source),
                        mapped_error_receiver{&loop, &count, &error, &agent});
  std::jthread driver([&] { loop.run(); });
  auto driver_id = driver.get_id();

  ex::start(op);

  driver.join();

  return count == 1 && error && agent == driver_id;
}

struct ref_sensitive {
  using sender_concept = ex::sender_tag;

  ex::inline_scheduler get_env() const noexcept { return {}; }

  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    if constexpr (std::is_lvalue_reference_v<Self>) {
      return ex::completion_signatures<ex::set_error_t(int)>{};
    } else {
      return ex::completion_signatures<ex::set_value_t()>{};
    }
  }

  template <class R> auto connect(R receiver) & {
    return ex::connect(ex::just_error(42), std::move(receiver));
  }

  template <class R> auto connect(R receiver) && {
    return ex::connect(ex::just(), std::move(receiver));
  }
};

bool ref_sensitive_placement() {
  using Scheduler = ex::get_completion_scheduler_t<ex::set_value_t>;

  using Domain = ex::get_completion_domain_t<ex::set_value_t>;

  using Env = ex::env<>;

  ex::run_loop loop;
  auto recovery = ref_sensitive{} | ex::let_error([&](int &) noexcept {
                    return ex::schedule(loop.get_scheduler());
                  });

  static_assert(!has_completion_query<Scheduler, decltype(recovery), Env>);

  static_assert(!has_completion_query<Domain, decltype(recovery), Env>);

  auto converted = ref_sensitive{} | ex::upon_error([](int) noexcept {});

  static_assert(!has_completion_query<Scheduler, decltype(converted), Env>);

  int result = 0;

  std::thread::id thread;
  auto operation =
      ex::connect(recovery, scheduled_receiver{{}, &loop, &result, &thread});
  std::jthread driver([&] { loop.run(); });
  const auto driver_id = driver.get_id();

  ex::start(operation);

  driver.join();

  return result == 42 && thread == driver_id;
}

struct local_flag {};

struct flagged_environment {
  bool query(local_flag) const noexcept { return true; }
};

template <bool Delegates> struct routed_schedule {
  using sender_concept = ex::sender_tag;
  using scheduler = decltype(std::declval<ex::run_loop &>().get_scheduler());

  scheduler local, fallback;

  struct delegating_scheduler {
    using scheduler_concept = ex::scheduler_tag;
    scheduler local, fallback;

    auto schedule() const noexcept { return ex::schedule(fallback); }

    auto query(ex::get_forward_progress_guarantee_t) const noexcept {
      return ex::get_forward_progress_guarantee(fallback);
    }

    template <class E>
    scheduler query(ex::get_completion_scheduler_t<ex::set_value_t>,
                    const E &) const noexcept {
      if constexpr (requires(const E &env) { env.query(local_flag{}); })
        return local;
      else
        return fallback;
    }

    bool operator==(const delegating_scheduler &) const noexcept = default;
  };

  struct attributes {
    delegating_scheduler scheduler;

    template <class E>
    auto query(ex::get_completion_scheduler_t<ex::set_value_t> key,
               const E &env) const noexcept {
      if constexpr (Delegates)
        return scheduler;
      else
        return scheduler.query(key, env);
    }
  };

  attributes get_env() const noexcept { return {{local, fallback}}; }

  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    return ex::completion_signatures<ex::set_value_t()>{};
  }

  template <class R> auto connect(R receiver) const {
    auto placement = ex::get_completion_scheduler<ex::set_value_t>(
        get_env(), ex::get_env(receiver));

    return ex::connect(ex::schedule(placement), std::move(receiver));
  }
};

struct routed_receiver : scheduled_receiver {
  flagged_environment get_env() const noexcept { return {}; }
};

template <bool Delegates> bool forwarded_query_placement() {
  ex::run_loop local, fallback;

  auto same = routed_schedule<Delegates>{local.get_scheduler(),
                                         fallback.get_scheduler()} |
              ex::then([]() noexcept {});
  if (ex::get_completion_scheduler<ex::set_value_t>(
          ex::get_env(same), flagged_environment{}) != fallback.get_scheduler())
    return false;

  int result = 0;

  std::thread::id thread;
  auto operation =
      ex::connect(same, routed_receiver{{{}, &fallback, &result, &thread}});
  std::jthread driver([&] { fallback.run(); });
  const auto driver_id = driver.get_id();

  ex::start(operation);

  driver.join();

  return result == 42 && thread == driver_id;
}

bool completion_placement() {
  using ValueScheduler = ex::get_completion_scheduler_t<ex::set_value_t>;

  using ValueDomain = ex::get_completion_domain_t<ex::set_value_t>;

  using ErrorScheduler = ex::get_completion_scheduler_t<ex::set_error_t>;

  using Plain = ex::env<>;

  using Stoppable = decltype(ex::prop{ex::get_stop_token, std::stop_token{}});

  ex::run_loop loop;

  const auto pool = ex::get_parallel_scheduler();

  std::thread::id upstream, downstream;

  int result = 0;

  auto crossing = ex::schedule(pool) | ex::let_value([&]() noexcept {
                    upstream = std::this_thread::get_id();

                    return ex::schedule(loop.get_scheduler());
                  });

  using Crossing = decltype(crossing);

  static_assert(!has_completion_query<ValueScheduler, Crossing>);

  static_assert(!has_completion_query<ValueScheduler, Crossing, Stoppable>);

  static_assert(!has_completion_query<ValueDomain, Crossing>);

  static_assert(!has_completion_query<ValueDomain, Crossing, Stoppable>);

  static_assert(!has_completion_query<ErrorScheduler, Crossing, Stoppable>);

  auto operation = ex::connect(
      std::move(crossing), scheduled_receiver{{}, &loop, &result, &downstream});
  std::jthread driver([&] { loop.run(); });
  const auto driver_id = driver.get_id();

  ex::start(operation);

  driver.join();

  if (result != 42 || downstream != driver_id || upstream == driver_id ||
      upstream == std::this_thread::get_id())
    return false;

  ex::run_loop recovery;
  const auto local = recovery.get_scheduler();
  auto stopped = ex::schedule(local) | ex::upon_stopped([]() noexcept {});

  using Recovery = decltype(stopped);

  static_assert(!has_completion_query<ValueScheduler, Recovery>);

  static_assert(!has_completion_query<ValueScheduler, Recovery, Stoppable>);

  static_assert(has_completion_query<ValueScheduler, Recovery, Plain>);

  if (ValueScheduler{}(ex::get_env(stopped), Plain{}) != local)
    return false;

  std::stop_source stop;
  stop.request_stop();

  result = 0;
  auto recover = ex::connect(
      std::move(stopped),
      scheduled_receiver{stop.get_token(), &recovery, &result, &downstream});
  ex::start(recover);

  recovery.run();

  if (result != 42 || downstream != std::this_thread::get_id())
    return false;

  auto same = ex::schedule(pool) | ex::then([]() noexcept {});

  using Same = decltype(same);

  static_assert(has_completion_query<ValueDomain, Same>);

  static_assert(has_completion_query<ValueDomain, Same, Plain>);

  auto throwing = ex::schedule(pool) | ex::then([] { throw 42; });

  static_assert(
      !has_completion_query<ErrorScheduler, decltype(throwing), Plain>);

  return ValueScheduler{}(ex::get_env(same)) == pool &&
         ValueScheduler{}(ex::get_env(same), Plain{}) == pool;
}

bool nested_completion_projection() {
  ex::run_loop loop;

  ex::run_loop outer_loop;

  const auto local = loop.get_scheduler();

  const auto outer = ex::prop{ex::get_scheduler, outer_loop.get_scheduler()};

  auto make_source = [&] {
    return ex::write_env(ex::continues_on(ex::just(), ex::inline_scheduler{}),
                         ex::prop{ex::get_scheduler, local});
  };
  auto direct = make_source();
  auto mapped = ex::then(make_source(), []() noexcept {});
  auto nested =
      ex::write_env(std::move(mapped),
                    ex::prop{ex::get_scheduler, outer_loop.get_scheduler()});

  static_assert(ex::sender_in<decltype(nested), ex::env<>>);

  const auto &query = ex::get_completion_scheduler<ex::set_value_t>;

  static_assert(std::same_as<decltype(query(ex::get_env(nested), ex::env<>{})),
                             decltype(loop.get_scheduler())>);

  return query(ex::get_env(direct), outer) == local &&
         query(ex::get_env(nested), outer) == local;
}

} // namespace

int main() {
  using namespace boost::ut;

  "algorithms"_test = [] { expect(algorithms()); };

  "errors"_test = [] { expect(errors()); };

  "values_and_environments"_test = [] { expect(values_and_environments()); };

  "loops"_test = [] { expect(loops()); };

  "completion_placement"_test = [] { expect(completion_placement()); };

  "mapped_error_runtime"_test = [] { expect(mapped_error_runtime()); };

  "ref_sensitive_placement"_test = [] { expect(ref_sensitive_placement()); };

  "forwarded_query_placement_direct"_test = [] {
    expect(forwarded_query_placement<false>());
  };

  "forwarded_query_placement_delegated"_test = [] {
    expect(forwarded_query_placement<true>());
  };

  "nested_completion_projection"_test = [] {
    expect(nested_completion_projection());
  };

  return cfg<override>.run();
}

namespace signature_test {

struct any_void {
  template <class T> void operator()(T &&) const noexcept;
};

struct not_invocable {
  void operator()(int, int) const noexcept;
};

template <class A, class B> using fan = decltype(ex::when_all(A{}, B{}));

struct nested_mixed {
  dep operator()(int &) const noexcept;
  bad operator()(double &) const noexcept;
};

struct nested_invalid_callback {
  dep operator()(int &) const noexcept;
  int operator()(double &) const noexcept;
};

using unary = decltype(ex::then(good{}, to_long{}));
static_assert(std::same_as<ex::completion_signatures_of_t<unary, E>,
                           ex::completion_signatures<ex::set_value_t(long)>>);
using invalid = decltype(ex::then(good{}, not_invocable{}));
static_assert(unusable<invalid> && unusable<invalid, E>);
using nested = decltype(ex::then(ex::read_env(ex::get_stop_token), any_void{}));
static_assert(ex::dependent_sender<nested> && unusable<nested>);
static_assert(ex::sender_in<nested, E>);
static_assert(std::same_as<ex::completion_signatures_of_t<nested, E>,
                           ex::completion_signatures<ex::set_value_t()>>);
using variant_pipeline =
    decltype(ex::into_variant(dep{} | ex::then(to_long{})));
static_assert(ex::dependent_sender<variant_pipeline> &&
              unusable<variant_pipeline>);
static_assert(ex::sender_in<variant_pipeline, E>);
using all = fan<good, good>;
static_assert(
    std::same_as<ex::completion_signatures_of_t<all, E>,
                 ex::completion_signatures<ex::set_value_t(int, int)>>);
using allvar = decltype(ex::when_all_with_variant(multi{}, dep{}));
static_assert(ex::dependent_sender<allvar> && ex::sender_in<allvar, E>);
using written = decltype(ex::write_env(ex::read_env(ex::get_stop_token), E{}));
static_assert(ex::sender_in<written, E>);
// For nested discovery choose signature-list order after validating let
// callbacks.
using mixed = decltype(ex::let_value(multi{}, nested_mixed{}));
using reversed = decltype(ex::let_value(reverse_multi{}, nested_mixed{}));
using invalid_callback =
    decltype(ex::let_value(multi{}, nested_invalid_callback{}));
#if defined(FLOW_EXECUTION_CXX26_PACKS)
static_assert(ex::dependent_sender<mixed>);
#else
static_assert(!ex::dependent_sender<mixed>);
#endif
static_assert(!ex::dependent_sender<reversed>);
static_assert(!ex::dependent_sender<invalid_callback>);
static_assert(unusable<mixed, E> && unusable<reversed, E> &&
              unusable<invalid_callback, E>);
using valid_let =
    decltype(ex::let_value(good{}, [](int &) noexcept { return ex::just(2); }));
static_assert(ex::sender_in<valid_let, E>);
using stopped = leaf<ex::set_value_t(int), ex::set_stopped_t()>;
using optional = decltype(ex::stopped_as_optional(stopped{}));
static_assert(ex::sender_in<optional, E>);
using bulk = decltype(ex::bulk(good{}, ex::seq, 2, [](int, int &) noexcept {}));
static_assert(ex::sender_in<bulk, E>);
using invalid_bulk =
    decltype(ex::bulk(good{}, ex::seq, 2, [](int) noexcept {}));
static_assert(unusable<invalid_bulk, E>);
using transition = decltype(ex::continues_on(dep{}, ex::inline_scheduler{}));
static_assert(ex::dependent_sender<transition> && ex::sender_in<transition, E>);

using errors = leaf<ex::set_error_t(int), ex::set_error_t(double)>;
using reversed_errors = leaf<ex::set_error_t(double), ex::set_error_t(int)>;
using stop = leaf<ex::set_stopped_t()>;

template <class S> struct on_stop {
  S operator()() const noexcept;
};

using error_mix = decltype(ex::let_error(errors{}, nested_mixed{}));
using error_reverse =
    decltype(ex::let_error(reversed_errors{}, nested_mixed{}));
using error_invalid =
    decltype(ex::let_error(errors{}, nested_invalid_callback{}));
#if defined(FLOW_EXECUTION_CXX26_PACKS)
static_assert(ex::dependent_sender<error_mix>);
#else
static_assert(!ex::dependent_sender<error_mix>);
#endif
static_assert(unusable<error_mix, E>);
static_assert(!ex::dependent_sender<error_reverse> &&
              unusable<error_reverse, E>);
static_assert(!ex::dependent_sender<error_invalid> &&
              unusable<error_invalid, E>);
using stopped_dep = decltype(ex::let_stopped(stop{}, on_stop<dep>{}));
using stopped_bad = decltype(ex::let_stopped(stop{}, on_stop<bad>{}));
using stopped_foreign =
    decltype(ex::let_stopped(stop{}, on_stop<foreign_throw>{}));
static_assert(ex::dependent_sender<stopped_dep> &&
              ex::sender_in<stopped_dep, E>);
static_assert(!ex::dependent_sender<stopped_bad> && unusable<stopped_bad, E>);
static_assert(ex::dependent_sender<stopped_foreign> ==
              ex::dependent_sender<foreign_throw>);
static_assert(exact_int<decltype(ex::let_stopped(good{}, on_stop<bad>{})), E>);
static_assert(exact_int<decltype(ex::let_error(good{}, not_invocable{})), E>);
static_assert(
    std::same_as<ex::completion_signatures_of_t<
                     decltype(ex::let_value(stop{}, not_invocable{})), E>,
                 ex::completion_signatures<ex::set_stopped_t()>>);
static_assert(unusable<decltype(ex::upon_error(bad{}, to_long{})), E>);
static_assert(unusable<decltype(ex::upon_stopped(bad{}, on_stop<int>{})), E>);
static_assert(unusable<decltype(ex::unstoppable(bad{})), E>);
static_assert(unusable<decltype(ex::write_env(bad{}, E{})), E>);
static_assert(
    unusable<decltype(ex::continues_on(bad{}, ex::inline_scheduler{})), E>);
using join = decltype(std::declval<ex::counting_scope &>().join());
static_assert(ex::dependent_sender<join> && unusable<join, E>);
static_assert(ex::sender_in<
              join, ex::prop<ex::get_start_scheduler_t, ex::inline_scheduler>>);

using scheduled = ex::schedule_result_t<ex::parallel_scheduler>;
using parallel_bulk = decltype(ex::bulk_chunked(
    std::declval<scheduled>(), ex::par, 2, [](int, int) noexcept {}));
using malformed_bulk = decltype(ex::bulk_chunked(
    std::declval<scheduled>(), ex::par, 2, [](int) noexcept {}));
static_assert(ex::sender_in<parallel_bulk, E> && unusable<malformed_bulk, E>);
} // namespace signature_test
