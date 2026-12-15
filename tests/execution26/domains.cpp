#include <sched-flow/execution26.hpp>

#include <array>
#include <concepts>
#include <memory>
#include <type_traits>
#include <utility>
#include <variant>

namespace {

namespace ex = sched_flow::execution26;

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
  auto closure = increment{} | increment{};

  auto consuming = increment{} | scale(2);

  return domain_order() && (opaque_leaf{40} | closure).value == 42 &&
                 (opaque_leaf{19} | closure).value == 21 &&
                 (opaque_leaf{20} | std::move(consuming)).value == 42
             ? 0
             : 1;
}
