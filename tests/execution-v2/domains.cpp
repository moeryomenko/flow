#include "consumer/domain-transform-fixtures.hpp"
#include <flow/execution.hpp>

#include <boost/ut.hpp>

#include <array>
#include <concepts>
#include <cstdlib>
#include <exception>
#include <memory>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>

namespace execution_domain_test {

struct tuple_tag {};

struct tuple_leaf {
  using sender_concept = flow::execution::sender_tag;

  template <std::size_t Index> auto get() const noexcept {
    if constexpr (Index == 0) {
      return tuple_tag{};
    } else {
      return 42;
    }
  }
};

struct void_elements {
  using sender_concept = flow::execution::sender_tag;

  template <std::size_t Index> void get() const noexcept {}
};

struct void_tuple_element {
  using sender_concept = flow::execution::sender_tag;
  template <std::size_t Index> int get() const noexcept { return 0; }
};

struct missing_tuple_element {
  using sender_concept = flow::execution::sender_tag;
  template <std::size_t Index> int get() const noexcept { return 0; }
};

struct negative_tuple_size {
  using sender_concept = flow::execution::sender_tag;
};

struct runtime_tuple_size {
  using sender_concept = flow::execution::sender_tag;
};

struct fractional_tuple_size {
  using sender_concept = flow::execution::sender_tag;
};

struct adl_leaf {
  using sender_concept = flow::execution::sender_tag;
};

template <std::size_t Index> auto get(adl_leaf) noexcept {
  if constexpr (Index == 0)
    return tuple_tag{};
  else
    return 42;
}

struct deleted_member_leaf {
  using sender_concept = flow::execution::sender_tag;
  template <std::size_t Index> void get() = delete;
};

template <std::size_t Index> auto get(deleted_member_leaf) noexcept {
  if constexpr (Index == 0)
    return tuple_tag{};
  else
    return 42;
}

struct private_member_leaf {
  using sender_concept = flow::execution::sender_tag;

private:
  template <std::size_t Index> void get();
};

template <std::size_t Index> auto get(private_member_leaf) noexcept {
  if constexpr (Index == 0)
    return tuple_tag{};
  else
    return 42;
}

struct inherited_probe_leaf : flow::execution::detail::tuple_get_fallback {
  using sender_concept = flow::execution::sender_tag;
};

template <std::size_t Index> auto get(inherited_probe_leaf) noexcept {
  if constexpr (Index == 0)
    return tuple_tag{};
  else
    return 42;
}

struct polymorphic_adl_leaf {
  using sender_concept = flow::execution::sender_tag;
  virtual ~polymorphic_adl_leaf() = default;
};

template <std::size_t Index> auto get(polymorphic_adl_leaf) noexcept {
  if constexpr (Index == 0)
    return tuple_tag{};
  else
    return 42;
}

struct final_adl_leaf final {
  using sender_concept = flow::execution::sender_tag;
};

template <std::size_t Index> auto get(final_adl_leaf) noexcept {
  if constexpr (Index == 0)
    return tuple_tag{};
  else
    return 42;
}

} // namespace execution_domain_test

namespace std {

template <>
struct tuple_size<execution_domain_test::tuple_leaf>
    : integral_constant<size_t, 2> {};

template <>
struct tuple_size<execution_domain_test::void_elements>
    : integral_constant<size_t, 2> {};

template <size_t Index>
struct tuple_element<Index, execution_domain_test::tuple_leaf> {
  using type = conditional_t<Index == 0, execution_domain_test::tuple_tag, int>;
};

template <size_t Index>
struct tuple_element<Index, execution_domain_test::void_elements>
    : tuple_element<Index, execution_domain_test::tuple_leaf> {};

template <>
struct tuple_size<execution_domain_test::void_tuple_element>
    : integral_constant<size_t, 2> {};

template <>
struct tuple_size<execution_domain_test::missing_tuple_element>
    : integral_constant<size_t, 2> {};

template <size_t I>
struct tuple_element<I, execution_domain_test::void_tuple_element> {
  using type = void;
};

template <>
struct tuple_element<0, execution_domain_test::missing_tuple_element> {
  using type = int;
};

template <> struct tuple_size<execution_domain_test::negative_tuple_size> {
  static constexpr int value = -1;
};

template <> struct tuple_size<execution_domain_test::runtime_tuple_size> {
  static int value;
};

template <> struct tuple_size<execution_domain_test::fractional_tuple_size> {
  static constexpr double value = 2.5;
};

template <>
struct tuple_size<execution_domain_test::adl_leaf>
    : integral_constant<size_t, 2> {};

template <>
struct tuple_size<execution_domain_test::deleted_member_leaf>
    : integral_constant<size_t, 2> {};

template <>
struct tuple_size<execution_domain_test::private_member_leaf>
    : integral_constant<size_t, 2> {};

template <>
struct tuple_size<execution_domain_test::inherited_probe_leaf>
    : integral_constant<size_t, 2> {};

template <>
struct tuple_size<execution_domain_test::polymorphic_adl_leaf>
    : integral_constant<size_t, 2> {};

template <>
struct tuple_size<execution_domain_test::final_adl_leaf>
    : integral_constant<size_t, 2> {};

template <size_t I>
struct tuple_element<I, execution_domain_test::adl_leaf>
    : tuple_element<I, execution_domain_test::tuple_leaf> {};

template <size_t I>
struct tuple_element<I, execution_domain_test::deleted_member_leaf>
    : tuple_element<I, execution_domain_test::tuple_leaf> {};

template <size_t I>
struct tuple_element<I, execution_domain_test::private_member_leaf>
    : tuple_element<I, execution_domain_test::tuple_leaf> {};

template <size_t I>
struct tuple_element<I, execution_domain_test::inherited_probe_leaf>
    : tuple_element<I, execution_domain_test::tuple_leaf> {};

template <size_t I>
struct tuple_element<I, execution_domain_test::polymorphic_adl_leaf>
    : tuple_element<I, execution_domain_test::tuple_leaf> {};

template <size_t I>
struct tuple_element<I, execution_domain_test::final_adl_leaf>
    : tuple_element<I, execution_domain_test::tuple_leaf> {};

} // namespace std

namespace {

namespace ex = flow::execution;

struct initial;
struct intermediate;
struct normalized;
struct trace;

struct first_domain {
  constexpr intermediate transform_sender(ex::set_value_t, initial,
                                          const trace &) const noexcept;
};

struct second_domain {
  constexpr intermediate transform_sender(ex::set_value_t, intermediate,
                                          const trace &) const noexcept;
};

struct start_domain {
  constexpr normalized transform_sender(ex::start_t, intermediate,
                                        const trace &) const noexcept;
  constexpr normalized transform_sender(ex::start_t, normalized,
                                        const trace &) const noexcept;
};

struct trace {
  std::array<int, 5> observed{};
  std::size_t count = 0;

  trace() = default;
  trace(trace &&) = delete;

  constexpr start_domain query(ex::get_domain_t) const noexcept { return {}; }

  constexpr void record(int event) noexcept { observed[count++] = event; }
};

template <class Domain> struct domain_attributes {
  constexpr Domain query(ex::get_completion_domain_t<>) const noexcept {
    return {};
  }
};

struct initial {
  using sender_concept = ex::sender_tag;
  trace *events;

  constexpr domain_attributes<first_domain> get_env() const noexcept {
    return {};
  }
};

struct intermediate {
  using sender_concept = ex::sender_tag;
  trace *events;

  constexpr domain_attributes<second_domain> get_env() const noexcept {
    return {};
  }
};

template <class R> struct final_state {
  using operation_state_concept = ex::operation_state_tag;

  constexpr final_state(trace *events, R receiver) noexcept
      : events(events), receiver(std::move(receiver)) {}
  final_state(final_state &&) = delete;

  constexpr void start() & noexcept {
    events->record(5);
    ex::set_value(std::move(receiver), 42);
  }

  trace *events;
  R receiver;
};

struct normalized {
  using sender_concept = ex::sender_tag;
  trace *events;

  template <class Self, class Env>
    requires std::same_as<Env, const trace &>
  static consteval auto get_completion_signatures() {
    return ex::completion_signatures<ex::set_value_t(int)>{};
  }

  template <class R> constexpr auto connect(R receiver) const noexcept {
    return final_state<R>{events, std::move(receiver)};
  }
};

constexpr intermediate
first_domain::transform_sender(ex::set_value_t, initial source,
                               const trace &) const noexcept {
  source.events->record(1);

  return {source.events};
}

constexpr intermediate
second_domain::transform_sender(ex::set_value_t, intermediate source,
                                const trace &) const noexcept {
  source.events->record(2);

  return source;
}

constexpr normalized
start_domain::transform_sender(ex::start_t, intermediate source,
                               const trace &) const noexcept {
  source.events->record(3);

  return {source.events};
}

constexpr normalized
start_domain::transform_sender(ex::start_t, normalized source,
                               const trace &) const noexcept {
  source.events->record(4);

  return source;
}

struct observer {
  using receiver_concept = ex::receiver_tag;
  trace &events;
  int &value;
  constexpr const trace &get_env() const noexcept { return events; }
  constexpr void set_value(int result) && noexcept { value = result; }
};

template <bool Throws> struct consume_argument;

template <bool Throws, class Domain = consume_argument<Throws>>
struct argument {
  using sender_concept = ex::sender_tag;
  trace *events;

  explicit argument(trace *events) noexcept : events(events) {}
  argument(const argument &other) noexcept : events(other.events) {
    events->record(1);
  }
  argument(argument &&other) noexcept(!Throws) : events(other.events) {
    events->record(2);
    if constexpr (Throws) {
      throw 2;
    }
  }

  domain_attributes<Domain> get_env() const noexcept { return {}; }
};

template <bool Throws> struct consume_argument {
  normalized transform_sender(ex::set_value_t, argument<Throws> item,
                              const trace &) const noexcept(Throws) {
    item.events->record(3);
    return {item.events};
  }
};

struct overloaded {
  normalized transform_sender(ex::set_value_t, int,
                              const trace &) const = delete;
  normalized transform_sender(ex::set_value_t, argument<false, overloaded> item,
                              const trace &) const noexcept {
    item.events->record(3);
    return {item.events};
  }
};

struct generic {
  normalized transform_sender(ex::set_value_t, auto item,
                              const trace &) const noexcept {
    item.events->record(3);
    return {item.events};
  }
};

template <class Result> struct make_argument {
  make_argument() = default;
  make_argument(make_argument &&) = delete;

  Result transform_sender(this make_argument, ex::set_value_t,
                          const auto &source, const trace &) noexcept {
    if constexpr (std::is_reference_v<Result>) {
      return static_cast<Result>(source.item);
    } else {
      return Result(source.item.events);
    }
  }
};

template <class Result> struct argument_source {
  using sender_concept = ex::sender_tag;
  std::remove_reference_t<Result> &item;
  domain_attributes<make_argument<Result>> get_env() const noexcept {
    return {};
  }
};

using tracked = argument<true>;
using by_value = argument_source<tracked>;
static_assert(signature_test::exact_int<by_value, const trace &>);
static_assert(
    !noexcept(ex::transform_sender(std::declval<argument_source<tracked &&>>(),
                                   std::declval<const trace &>())));

normalized literal(by_value source, const trace &env) noexcept(
    noexcept(start_domain().transform_sender(
        ex::start_t{},
        ex::default_domain().transform_sender(
            ex::set_value_t{},
            consume_argument<true>().transform_sender(
                ex::set_value_t{},
                make_argument<tracked>().transform_sender(ex::set_value_t{},
                                                          source, env),
                env),
            env),
        env))) {
  return start_domain().transform_sender(
      ex::start_t{},
      ex::default_domain().transform_sender(
          ex::set_value_t{},
          consume_argument<true>().transform_sender(
              ex::set_value_t{},
              make_argument<tracked>().transform_sender(ex::set_value_t{},
                                                        source, env),
              env),
          env),
      env);
}

struct lifetime_trace {
  static inline thread_local std::array<int, 16> events{};
  static inline thread_local unsigned count{};
  static inline thread_local int fail{};

  static void record(int event) noexcept { events.at(count++) = event; }
};

struct outer_domain;
struct inner_domain;
struct timed_sender {
  using sender_concept = ex::sender_tag;
  int id;
  ~timed_sender() { lifetime_trace::record(-id); }

  domain_attributes<inner_domain> get_env() const noexcept { return {}; }
};

using timed_env = domain_transform_test::start_env<outer_domain>;

struct timed_producer {
  timed_sender transform_sender(ex::set_value_t, const auto &,
                                const timed_env &) const noexcept {
    lifetime_trace::record(3);
    return {3};
  }
};

struct timed_source {
  using sender_concept = ex::sender_tag;
  domain_attributes<timed_producer> get_env() const noexcept { return {}; }
};

struct inner_domain {
  inner_domain() noexcept { lifetime_trace::record(2); }
  inner_domain(inner_domain &&) = delete;
  ~inner_domain() { lifetime_trace::record(-2); }

  timed_sender transform_sender(ex::set_value_t, auto item,
                                const timed_env &) const {
    lifetime_trace::record(item.id);
    if (lifetime_trace::fail == 3)
      throw std::exception{};
    return {4};
  }
};

struct outer_domain {
  outer_domain() noexcept { lifetime_trace::record(1); }
  outer_domain(outer_domain &&) = delete;
  ~outer_domain() { lifetime_trace::record(-1); }

  timed_sender transform_sender(ex::start_t, auto item,
                                const timed_env &) const {
    lifetime_trace::record(item.id);
    if (lifetime_trace::fail == 4)
      throw std::exception{};
    return {5};
  }
};

timed_sender literal_lifetime(const timed_env &env) {
  return outer_domain().transform_sender(
      ex::start_t{},
      inner_domain().transform_sender(
          ex::set_value_t{},
          timed_producer().transform_sender(ex::set_value_t{}, timed_source{},
                                            env),
          env),
      env);
}

auto lifetime_events(bool literal, int fail) {
  lifetime_trace::count = 0;
  lifetime_trace::events = {};
  lifetime_trace::fail = fail;
  timed_env env;
  static_assert(!noexcept(ex::transform_sender(timed_source{}, env)));
  try {
    if (literal)
      (void)literal_lifetime(env);
    else
      (void)ex::transform_sender(timed_source{}, env);
  } catch (const std::exception &) {
    lifetime_trace::record(10 + fail);
  }
  return lifetime_trace::events;
}

// A constructor default argument is part of the caller's full-expression.
// Observe its lifetime independently of the borrowed object.
struct argument_guard {
  static inline thread_local int live = 0;
  argument_guard() noexcept { ++live; }
  ~argument_guard() { --live; }
};

struct guarded_domain;

template <int I> struct guarded_item {
  guarded_item() = default;
  guarded_item(guarded_item &&) = delete;
  domain_attributes<guarded_domain> get_env() const noexcept { return {}; }
};

using guarded_source = domain_transform_test::source<guarded_domain>;

struct guarded_domain {
  guarded_domain(const argument_guard & = {}) noexcept {}
  guarded_domain(guarded_domain &&) = delete;

  guarded_item<0> owned;

  static const guarded_item<3> transform_sender(ex::set_value_t,
                                                const guarded_source &,
                                                const auto &) noexcept {
    return {};
  }

  template <int I>
    requires(I > 0)
  const guarded_item<I - 1>
  transform_sender(ex::set_value_t, guarded_item<I>, const auto &,
                   const argument_guard & = {}) const noexcept {
    return {};
  }

  const guarded_item<0> &transform_sender(ex::set_value_t, guarded_item<0> &&,
                                          const auto &) const = delete;

  const guarded_item<0> &transform_sender(ex::set_value_t,
                                          const guarded_item<0> &&,
                                          const auto &) const noexcept {
    return owned;
  }

  int transform_sender(ex::start_t, const guarded_item<0> &,
                       const auto &) const noexcept {
    return argument_guard::live;
  }

  int transform_sender(ex::start_t, int result, const auto &) const noexcept {
    return result;
  }
};

using guarded_env = domain_transform_test::start_env<guarded_domain>;

int literal_guards(const guarded_env &env) noexcept {
  return guarded_domain().transform_sender(
      ex::start_t{},
      guarded_domain().transform_sender(
          ex::start_t{},
          guarded_domain().transform_sender(
              ex::set_value_t{},
              guarded_domain().transform_sender(
                  ex::set_value_t{},
                  guarded_domain().transform_sender(
                      ex::set_value_t{},
                      guarded_domain().transform_sender(
                          ex::set_value_t{},
                          guarded_domain().transform_sender(
                              ex::set_value_t{}, guarded_source{}, env),
                          env),
                      env),
                  env),
              env),
          env),
      env);
}

struct owner_domain;
struct owner {
  explicit owner(int &live) noexcept : live(live) { ++live; }
  owner(owner &&) = delete;
  ~owner() { --live; }

  domain_attributes<owner_domain> get_env() const noexcept { return {}; }
  int &live;
};

struct borrow_env {};
struct read_view;
struct view {
  int &live;
  domain_attributes<read_view> get_env() const noexcept { return {}; }
};

struct read_view {
  auto transform_sender(ex::set_value_t, view item,
                        const borrow_env &) const noexcept {
    return ex::just(item.live);
  }
};

struct owner_domain {
  // The concrete reference overload wins even though a by-value
  // specialization with exactly the same return type exists.
  view transform_sender(ex::set_value_t, auto,
                        const borrow_env &) const noexcept {
    std::abort();
  }
  view transform_sender(ex::set_value_t, owner &&item,
                        const borrow_env &) const noexcept {
    return {item.live};
  }

  owner &&transform_sender(ex::set_value_t, owner &&item,
                           const auto &) const noexcept {
    return std::move(item);
  }
};

struct make_owner {
  owner transform_sender(ex::set_value_t, const auto &source,
                         const auto &) const noexcept {
    return owner(source.live);
  }
};

struct owner_source {
  using sender_concept = ex::sender_tag;
  int &live;
  domain_attributes<make_owner> get_env() const noexcept { return {}; }
};

struct read_owner {
  auto transform_sender(ex::start_t, owner &&item,
                        const auto &) const noexcept {
    return ex::just(item.live);
  }
};

using missing_start = ex::env<>;
static_assert(!ex::sender<owner>);
static_assert(
    !domain_transform_test::transformable<owner_source, missing_start>);
static_assert(!domain_transform_test::connectable<owner_source, missing_start>);
static_assert(signature_test::unusable<owner_source, missing_start>);

struct relay {
  template <class Self, class... E> static consteval auto signatures() {
    return ex::get_completion_signatures<
        decltype(std::declval<Self>().template get<1>()), E...>();
  }

  template <class Self, class R>
  static constexpr auto connect(Self &&self, R &&receiver) noexcept(
      noexcept(ex::connect(std::forward<Self>(self).template get<1>(),
                           std::forward<R>(receiver)))) {
    return ex::connect(std::forward<Self>(self).template get<1>(),
                       std::forward<R>(receiver));
  }
};

using nested =
    decltype(ex::detail::make_sender<relay>(std::monostate{}, initial{}));
static_assert(std::same_as<ex::tag_of_t<nested>, relay>);
static_assert(ex::sender_in<initial, const trace &>);
static_assert(!ex::sender_in<initial>);
static_assert(!ex::sender_in<initial, ex::env<>>);
static_assert(!ex::sender_in<nested>);
static_assert(ex::sender_in<nested, const trace &>);
static_assert(
    std::same_as<ex::completion_signatures_of_t<nested, const trace &>,
                 ex::completion_signatures<ex::set_value_t(int)>>);
static_assert(std::same_as<decltype(ex::transform_sender(
                               initial{}, std::declval<const trace &>())),
                           normalized>);

struct opaque_leaf {
  using sender_concept = ex::sender_tag;
  int value;
};

template <class S>
concept has_expression_tag = requires { typename ex::tag_of_t<S>; };

static_assert(!has_expression_tag<opaque_leaf>);
static_assert(std::same_as<ex::tag_of_t<execution_domain_test::tuple_leaf>,
                           execution_domain_test::tuple_tag>);
static_assert(!has_expression_tag<execution_domain_test::void_elements>);
static_assert(!has_expression_tag<execution_domain_test::void_tuple_element>);
static_assert(
    !has_expression_tag<const execution_domain_test::missing_tuple_element &>);
static_assert(!has_expression_tag<execution_domain_test::negative_tuple_size>);
static_assert(!has_expression_tag<execution_domain_test::runtime_tuple_size>);
static_assert(
    !has_expression_tag<execution_domain_test::fractional_tuple_size>);
static_assert(std::same_as<ex::tag_of_t<execution_domain_test::adl_leaf>,
                           execution_domain_test::tuple_tag>);
static_assert(!has_expression_tag<execution_domain_test::deleted_member_leaf>);
static_assert(!has_expression_tag<execution_domain_test::private_member_leaf>);
static_assert(!has_expression_tag<execution_domain_test::final_adl_leaf>);
static_assert(!has_expression_tag<execution_domain_test::polymorphic_adl_leaf>);
static_assert(!has_expression_tag<execution_domain_test::inherited_probe_leaf>);

struct aggregate_tag {
  template <class S>
  constexpr auto transform_sender(ex::set_value_t, S &&source,
                                  const ex::env<> &) const noexcept {
    return ex::just(source.value);
  }
};

struct aggregate_leaf {
  using sender_concept = ex::sender_tag;
  aggregate_tag tag;
  int value;
  std::unique_ptr<int> extra;
};

static_assert(std::same_as<ex::tag_of_t<aggregate_leaf>, aggregate_tag>);
static_assert(ex::sender_in<aggregate_leaf, ex::env<>>);
static_assert(
    std::same_as<ex::completion_signatures_of_t<aggregate_leaf, ex::env<>>,
                 ex::completion_signatures<ex::set_value_t(int)>>);

struct aggregate_four {
  using sender_concept = ex::sender_tag;
  aggregate_tag tag;
  int value;
  std::unique_ptr<int> extra;
  int more;
};

struct aggregate_apply_tag {
  template <class S> constexpr int apply_sender(S &&source) const noexcept {
    return source.value;
  }
};

struct aggregate_sixteen {
  using sender_concept = ex::sender_tag;
  aggregate_tag tag;
  int a, b, c, d, e, f, g, h, i, j, k, l, m, n, o;
};

struct aggregate_seventeen {
  using sender_concept = ex::sender_tag;
  aggregate_tag tag;
  int a, b, c, d, e, f, g, h, i, j, k, l, m, n, o, p;
};
static_assert(std::same_as<ex::tag_of_t<aggregate_four>, aggregate_tag>);
static_assert(std::same_as<ex::tag_of_t<aggregate_sixteen>, aggregate_tag>);
#if !defined(FLOW_EXECUTION_CXX26_PACKS)
static_assert(!has_expression_tag<aggregate_seventeen>);
#else
static_assert(std::same_as<ex::tag_of_t<aggregate_seventeen>, aggregate_tag>);
#endif
static_assert(ex::sender_in<aggregate_four, ex::env<>>);

struct aggregate_base {
  [[no_unique_address]] aggregate_tag tag;
  [[no_unique_address]] std::monostate ignored;
};

struct aggregate_derived : aggregate_base {
  using sender_concept = ex::sender_tag;
};

struct aggregate_reference_tag {
  using sender_concept = ex::sender_tag;
  const aggregate_tag &tag;
  int value;
};

static_assert(
    std::same_as<ex::tag_of_t<const aggregate_derived &>, aggregate_tag>);
static_assert(
    std::same_as<ex::tag_of_t<aggregate_reference_tag>, aggregate_tag>);

#if defined(__has_builtin)
#if __has_builtin(__builtin_structured_binding_size)
struct mixed_members : aggregate_base {
  using sender_concept = ex::sender_tag;
  int value;
};

struct union_member {
  using sender_concept = ex::sender_tag;
  int value;
  union {
    int number;
    char code;
  };
};

static_assert(!has_expression_tag<mixed_members>);
static_assert(!has_expression_tag<union_member>);
static_assert(
    std::same_as<decltype(ex::transform_sender(mixed_members{}, ex::env<>{})),
                 mixed_members>);
#endif
#endif
static_assert(std::same_as<decltype(ex::transform_sender(
                               std::declval<opaque_leaf &>(), ex::env<>{})),
                           opaque_leaf &>);
static_assert(
    std::same_as<decltype(ex::transform_sender(opaque_leaf{0}, ex::env<>{})),
                 opaque_leaf>);

struct increment : ex::sender_adaptor_closure<increment> {
  constexpr opaque_leaf operator()(opaque_leaf source) const & noexcept {
    return {source.value + 1};
  }
};

struct scale : ex::sender_adaptor_closure<scale> {
  std::unique_ptr<int> factor;

  explicit scale(int factor) : factor(std::make_unique<int>(factor)) {}

  opaque_leaf operator()(opaque_leaf source) && noexcept {
    return {source.value * *factor};
  }
};

struct invalid_closure : ex::sender_adaptor_closure<invalid_closure> {
  constexpr int operator()(opaque_leaf) const noexcept { return 0; }
};

struct multiple_bases : increment,
                        ex::sender_adaptor_closure<multiple_bases> {};

struct explicit_move : ex::sender_adaptor_closure<explicit_move> {
  explicit_move() = default;
  explicit explicit_move(explicit_move &&) = default;
  constexpr opaque_leaf operator()(opaque_leaf source) && noexcept {
    return source;
  }
};

template <class L, class R>
concept pipeable = requires(L &&left, R &&right) {
  std::forward<L>(left) | std::forward<R>(right);
};

static_assert(pipeable<opaque_leaf, increment &>);
static_assert(!pipeable<opaque_leaf, invalid_closure>);
static_assert(!pipeable<opaque_leaf, multiple_bases>);
static_assert(!pipeable<increment, scale &>);
static_assert(pipeable<explicit_move, increment>);
static_assert(!pipeable<int, increment>);
static_assert(noexcept(increment{} | increment{}));
static_assert(noexcept(opaque_leaf{0} | (increment{} | increment{})));
static_assert((opaque_leaf{40} | (increment{} | increment{})).value == 42);

struct consume_tag {
  int amount = 0;

  constexpr int apply_sender(opaque_leaf source) const noexcept {
    return source.value + amount;
  }
};

struct consume_domain {
  constexpr int apply_sender(consume_tag &&tag,
                             opaque_leaf source) const noexcept {
    return source.value + 1 + tag.amount;
  }
};

static_assert(ex::apply_sender(ex::default_domain{}, consume_tag{100},
                               opaque_leaf{4}) == 4);
static_assert(ex::apply_sender(consume_domain{}, consume_tag{100},
                               opaque_leaf{4}) == 5);

bool domain_order() {
  trace events;

  int value = 0;

  auto source =
      ex::detail::make_sender<relay>(std::monostate{}, initial{&events});

  static_cast<void>(
      ex::get_completion_signatures<decltype(source), const trace &>());

  if (events.count != 0) {
    return false;
  }

  auto operation = ex::connect(std::move(source), observer{events, value});
  if (events.count != 4 || value != 0) {
    return false;
  }

  ex::start(operation);

  return value == 42 && events.observed == std::array{1, 2, 3, 4, 5};
}

} // namespace

int main() {
  using namespace boost::ut;

  "aggregate senders transform and apply"_test = [] {
    auto aggregate_result = ex::sync_wait(
        ex::transform_sender(aggregate_leaf{{}, 42, {}}, ex::env<>{}));
    auto four_result = ex::sync_wait(
        ex::transform_sender(aggregate_four{{}, 43, {}, 7}, ex::env<>{}));
    expect(eq(ex::apply_sender(ex::default_domain{}, aggregate_apply_tag{},
                               aggregate_four{{}, 44, {}, 7}),
              44));
    expect(static_cast<bool>(four_result)) << fatal;
    expect(eq(std::get<0>(*four_result), 43));
    expect(static_cast<bool>(aggregate_result)) << fatal;
    expect(eq(std::get<0>(*aggregate_result), 42));
  };

  "domain transformations preserve event order"_test = [] {
    expect(domain_order());
  };

  "domain calls preserve prvalues and genuine references"_test = [] {
    trace reference;
    trace actual;
    tracked control(&reference);
    tracked item(&actual);
    static_assert(noexcept(literal(by_value{control}, reference)));
    static_assert(noexcept(ex::transform_sender(by_value{item}, actual)));
    static_assert(
        std::same_as<decltype(literal(by_value{control}, reference)),
                     decltype(ex::transform_sender(by_value{item}, actual))>);

    (void)literal(by_value{control}, reference);
    (void)ex::transform_sender(by_value{item}, actual);
    expect(actual.observed == reference.observed);
    expect(actual.observed == std::array{3, 4, 0, 0, 0});

    actual.count = 0;
    (void)ex::transform_sender(argument_source<tracked &>{item}, actual);
    expect(actual.observed == std::array{1, 3, 4, 0, 0});

    actual.count = 0;
    expect(throws<int>([&] {
      (void)ex::transform_sender(argument_source<tracked &&>{item}, actual);
    }));
    expect(eq(actual.observed[0], 2));

    actual.count = 0;
    int value = 0;
    auto op = ex::connect(by_value{item}, observer{actual, value});
    ex::start(op);
    expect(actual.observed == std::array{3, 4, 5, 0, 0});
    expect(eq(value, 42));
  };

  "connected receiver is released with the operation"_test = [] {
    struct counted_receiver : observer {
      int *owners;
      counted_receiver(observer destination, int &live) noexcept
          : observer(destination), owners(&live) {
        ++*owners;
      }
      counted_receiver(counted_receiver &&other) noexcept
          : observer(other), owners(std::exchange(other.owners, nullptr)) {}
      ~counted_receiver() {
        if (owners)
          --*owners;
      }
    };
    trace events;
    tracked item(&events);
    int value = 0;
    int live = 0;
    {
      auto operation =
          ex::connect(by_value{item}, counted_receiver({events, value}, live));
      expect(eq(live, 1));
      ex::start(operation);
      expect(eq(value, 42));
    }
    expect(eq(live, 0));
    expect(events.observed == std::array{3, 4, 5, 0, 0});
  };

  "a potentially throwing consumer elides a nonthrowing move"_test = [] {
    trace events;
    argument<false> item(&events);
    using source = argument_source<argument<false>>;
    static_assert(!noexcept(ex::transform_sender(source{item}, events)));
    (void)ex::transform_sender(source{item}, events);
    expect(events.observed == std::array{3, 4, 0, 0, 0});
  };

  "domain and parameter lifetimes match the nested expression"_test = [] {
    for (int fail : {0, 3, 4}) {
      auto expected = lifetime_events(true, fail);
      auto actual = lifetime_events(false, fail);
      expect(eq(expected[0], 1));
      expect(actual == expected);
    }
  };

  "constructor and call arguments survive a domain-owned borrow"_test = [] {
    guarded_env env;
    static_assert(noexcept(ex::transform_sender(guarded_source{}, env)));
    const auto expected = literal_guards(env);
    expect(eq(expected, 10));
    expect(eq(argument_guard::live, 0));
    const auto observed = ex::transform_sender(guarded_source{}, env);
    expect(eq(observed, expected));
    expect(eq(argument_guard::live, 0));
  };

  "an explicit object argument is initialized directly"_test = [] {
    struct domain {
      domain() = default;
      domain(domain &&) noexcept { std::abort(); }

      void transform_sender() = delete;
      opaque_leaf transform_sender(
          this domain, ex::start_t, opaque_leaf item,
          const domain_transform_test::start_env<domain> &) noexcept {
        return item;
      }
    };
    domain_transform_test::start_env<domain> env;
    expect(eq(ex::transform_sender(opaque_leaf{42}, env).value, 42));
  };

  "overloaded and generic consumers elide moves"_test = [] {
    auto check = []<class Domain>() {
      trace events;
      argument<false, Domain> item(&events);
      using source = argument_source<argument<false, Domain>>;
      static_assert(noexcept(ex::transform_sender(source{item}, events)));
      (void)ex::transform_sender(source{item}, events);
      expect(events.observed == std::array{3, 4, 0, 0, 0});
    };
    check.template operator()<overloaded>();
    check.template operator()<generic>();
  };

  "an overloaded reference consumer can return a borrowed view"_test = [] {
    int live = 0;
    auto result = ex::transform_sender(owner_source{live}, borrow_env{});
    expect(eq(live, 0));
    expect(eq(std::get<0>(ex::sync_wait(std::move(result)).value()), 1));
  };

  "non-sender completion temporary lives through start"_test = [] {
    int live = 0;
    const domain_transform_test::start_env<read_owner> env{};
    auto result = ex::transform_sender(owner_source{live}, env);
    expect(eq(live, 0));
    expect(eq(std::get<0>(ex::sync_wait(std::move(result)).value()), 1));
  };

  "composed sender closures retain reuse and move semantics"_test = [] {
    auto closure = increment{} | increment{};
    auto consuming = increment{} | scale(2);

    expect(eq((opaque_leaf{40} | closure).value, 42));
    expect(eq((opaque_leaf{19} | closure).value, 21));
    expect(eq((opaque_leaf{20} | std::move(consuming)).value, 42));
  };

  return cfg<override>.run();
}

namespace signature_test {

struct domain_env;
struct end_source {
  using sender_concept = ex::sender_tag;
  template <class Self, class Env>
    requires std::same_as<Self, end_source> && std::same_as<Env, domain_env>
  static consteval auto get_completion_signatures() {
    return ex::completion_signatures<ex::set_value_t(long)>{};
  }
};

struct intermediate;
struct original;
struct completion_domain {
  constexpr intermediate transform_sender(ex::set_value_t, original,
                                          const auto &) const noexcept;
};

struct start_domain {
  constexpr end_source transform_sender(ex::start_t, intermediate,
                                        const auto &) const noexcept;
};

struct domain_env {
  constexpr start_domain query(ex::get_domain_t) const noexcept { return {}; }
};

struct domain_attrs {
  constexpr completion_domain
  query(ex::get_completion_domain_t<>) const noexcept {
    return {};
  }
};

struct original {
  using sender_concept = ex::sender_tag;
  constexpr domain_attrs get_env() const noexcept { return {}; }
  // With no environment transforms do not occur.
  template <class Self> static consteval V get_completion_signatures() {
    return {};
  }
};

struct intermediate {
  using sender_concept = ex::sender_tag;
  template <class Self, class... Env>
  static consteval int get_completion_signatures() {
    return 0;
  }
};

constexpr intermediate
completion_domain::transform_sender(ex::set_value_t, original,
                                    const auto &) const noexcept {
  return {};
}

constexpr end_source
start_domain::transform_sender(ex::start_t, intermediate,
                               const auto &) const noexcept {
  return {};
}

struct bad_domain {
  constexpr bad transform_sender(ex::start_t, good,
                                 const auto &) const noexcept {
    return {};
  }
};

struct bad_env {
  constexpr bad_domain query(ex::get_domain_t) const noexcept { return {}; }
};

static_assert(exact_int<original>);
static_assert(
    std::same_as<decltype(ex::transform_sender(original{}, domain_env{})),
                 end_source>);
static_assert(std::same_as<ex::completion_signatures_of_t<original, domain_env>,
                           ex::completion_signatures<ex::set_value_t(long)>>);
static_assert(unusable<original, E>); // completion transform alone selects
                                      // malformed member
static_assert(
    unusable<good, bad_env>); // start transform selects malformed member
static_assert(!ex::dependent_sender<original>);
} // namespace signature_test
