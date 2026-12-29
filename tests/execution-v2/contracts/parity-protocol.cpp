#include "bounded-support.hpp"
#include <string_view>

namespace {
namespace ex = flow::execution;
using item = decltype(ex::just(7));
using list = ex::item_types<item>;
struct custom {
  using sequence_sender_concept = ex::sequence_sender_tag;
  template <class> using item_types_for = ex::item_types<item, item>;
  template <class R>
    requires std::invocable<ex::subscribe_t,
                            decltype(ex::sequence_one(ex::just(7))), R>
  auto subscribe(R r) && {
    return ex::subscribe(ex::sequence_one(ex::just(7)), std::move(r));
  }
};
struct bad : custom {
  template <class> using item_types_for = ex::item_types<int>;
};
struct missing : custom {
  void subscribe() = delete;
};
struct special {};
struct dependent : custom {
  template <class E>
    requires std::same_as<E, special>
  using item_types_for = list;
};
struct alternatives : custom {
  template <class>
  using item_types_for =
      ex::item_types<item, decltype(ex::just()), decltype(ex::just(1, 2))>;
};
template <class T>
concept has_items = requires { typename ex::item_types_of_t<T>; };
struct disconnected {
  using sender_concept = ex::sender_tag;
  using completion_signatures = ex::completion_signatures<ex::set_value_t()>;
};
template <class Ack> struct destination {
  using receiver_concept = ex::receiver_tag;
  int *result;
  Ack ack;
  auto set_next(auto) { return std::move(ack); }
  void set_value() && noexcept { *result = 1; }
  void set_stopped() && noexcept { *result = 2; }
  template <class E> void set_error(E &&e) && noexcept {
    if constexpr (std::same_as<E, ex::consumption_error<int>>)
      *result = e.index == 0 ? e.cause : -1;
    else
      *result = -1;
  }
};
template <class S> bool verify(S source, auto ack, int expected) {
  int result{};
  auto op =
      ex::subscribe(std::move(source), destination{&result, std::move(ack)});
  ex::start(op);

  return result == expected;
}
template <class S> bool channels(S source) {
  static_assert(!ex::sequence_sender_to<S, destination<item>>);

  static_assert(!ex::sequence_sender_to<S, destination<disconnected>>);

  return verify(source, ex::just(), 1) &&
         verify(source, ex::just_stopped(), 2) &&
         verify(std::move(source), ex::just_error(47), 47);
}
} // namespace

int main(int argc, char **argv) {
  if (argc != 2)
    return 2;

  const std::string_view id(argv[1]);
  if (id == "P0-04")
    return !(channels(ex::sequence_one(ex::just(1))) &&
             channels(ex::iterate(std::vector{1})) &&
             channels(ex::transform_each(ex::iterate(std::vector{1}),
                                         [](int n) { return n; })) &&
             channels(custom{}));
  if (id == "P1-01")
    return !(std::same_as<ex::item_types_of_t<custom>, list> &&
             !has_items<bad> && !has_items<dependent> &&
             std::same_as<decltype(ex::get_item_types(dependent{}, special{})),
                          list> &&
             std::same_as<ex::item_types_of_t<alternatives>,
                          alternatives::item_types_for<special>>);
  if (id == "P1-02")
    return !(ex::sequence_sender_in<dependent, special> &&
             !ex::sequence_sender_in<dependent> &&
             !ex::sequence_sender_in<missing> && !ex::sequence_sender_in<bad>);
  if (id == "P1-03")
    return !(
        ex::sequence_receiver_of<destination<decltype(ex::just())>, list> &&
        !ex::sequence_receiver_of<destination<disconnected>, list> &&
        !ex::sequence_sender_to<custom, destination<item>> &&
        !ex::sequence_sender_to<dependent, destination<decltype(ex::just())>>);

  return 2;
}
