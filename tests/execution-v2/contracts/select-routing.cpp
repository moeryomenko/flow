#include "route-fixture.hpp"

#include <boost/ut.hpp>
#include <flow/execution.hpp>

#include <concepts>
#include <thread>
#include <tuple>
#include <utility>

namespace {
using namespace routing;
using namespace boost::ut;
using value = ex::set_value_t;
using first = value(int, long);
using second = value(int, short);
constexpr auto channel = ex::get_completion_scheduler<value>;

template <class... Sig> struct alternatives {
  using sender_concept = ex::sender_tag;
  template <class Self, class... Env>
  static consteval auto get_completion_signatures() {
    return ex::completion_signatures<Sig...>{};
  }
};

template <class S>
concept valid = ex::sender_in<S, ex::env<>>;
using mixed = alternatives<value(int), first>;
static_assert(!valid<decltype(ex::select<1>(mixed{}))>);
static_assert(!valid<decltype(ex::select<0, 0>(mixed{}))>);
static_assert(valid<decltype(ex::select<1>(ex::just_error(7)))>);
static_assert(valid<decltype(ex::select<1>(ex::just_stopped()))>);
using dependent =
    decltype(ex::select<0>(ex::read_env(ex::get_start_scheduler)));
static_assert(ex::dependent_sender<dependent>);
static_assert(!valid<dependent> && ex::sender_in<dependent, parent_env>);
using refs = decltype(ex::select<2, 0>(
    alternatives<value(int &, int, const long &&)>{}));
static_assert(std::same_as<ex::tag_of_t<refs>, ex::select_t>);
static_assert(std::same_as<decltype(std::declval<refs>().get<0>()),
                           std::index_sequence<2, 0> &&>);
static_assert(
    std::same_as<ex::completion_signatures_of_t<refs>,
                 ex::completion_signatures<value(const long &&, int &)>>);

struct tracked {
  int *moves;
  explicit tracked(int &count) : moves(&count) {}
  tracked(tracked &&other) noexcept : moves(other.moves) { ++*moves; }
};

struct input {
  using sender_concept = ex::sender_tag;
  int *address, *kept, *dropped;
  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    return ex::completion_signatures<value(int &, tracked, tracked)>{};
  }
  template <class R> struct operation {
    using operation_state_concept = ex::operation_state_tag;
    R r;
    int *address, *kept, *dropped;
    void start() & noexcept {
      ex::set_value(std::move(r), *address, tracked{*kept}, tracked{*dropped});
    }
  };
  template <class R> auto connect(R r) && noexcept {
    return operation<R>{std::move(r), address, kept, dropped};
  }
};

struct sink {
  using receiver_concept = ex::receiver_tag;
  int **seen;
  void set_value(tracked, int &i) && noexcept { *seen = &i; }
  void set_value(int &i, tracked, tracked &&) && noexcept { *seen = &i; }
};

enum class evidence { separate, common, group };
template <evidence K> struct routes {
  scheduler a, b;
  template <class Sig, class E>
    requires(K == evidence::separate &&
             (std::same_as<Sig, first> || std::same_as<Sig, second>))
  auto query(ex::signature_scheduler_t<Sig>, const E &) const noexcept {
    return std::same_as<Sig, first> ? a : b;
  }
  template <class E>
  auto query(ex::get_completion_scheduler_t<value>, const E &) const noexcept
    requires(K == evidence::common)
  {
    return b;
  }
  template <class E>
  auto shared_scheduler(ex::detail::shared_route<first, second>,
                        const E &) const noexcept
    requires(K == evidence::group)
  {
    return b;
  }
};

template <evidence K> struct choice {
  using sender_concept = ex::sender_tag;
  routes<K> attrs;
  bool alt;
  int *starts;
  auto get_env() const noexcept { return attrs; }
  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    return ex::completion_signatures<first, second>{};
  }
  template <class R> struct deliver {
    using receiver_concept = ex::receiver_tag;
    R r;
    bool alt;
    int *starts;
    void set_value() && noexcept {
      ++*starts;
      if (alt)
        ex::set_value(std::move(r), 7, short{2});
      else
        ex::set_value(std::move(r), 7, 1L);
    }
  };
  template <class R> auto connect(R r) && {
    auto site = alt || K != evidence::separate ? attrs.b : attrs.a;
    return ex::connect(ex::schedule(site),
                       deliver<R>{std::move(r), alt, starts});
  }
};

template <class S, class E>
concept published =
    requires(const S &s, const E &e) { channel(ex::get_env(s), e); };
template <class S, class Sig>
concept exact = requires(const S &s, const parent_env &e) {
  ex::get_env(s).query(ex::signature_scheduler_t<Sig>{}, e);
};

template <class S> void observe(S s, worker &target, parent_env parent) {
  static_assert(reads_start<S>);
  auto nested = ex::let_value(std::move(s), [](auto &...) {
    return ex::read_env(ex::get_start_scheduler) |
           ex::then([](scheduler start) {
             return std::pair{start, std::this_thread::get_id()};
           });
  });
  auto result = ex::sync_wait(ex::write_env(std::move(nested), parent));
  expect(result && std::get<0>(*result).first == target.loop.get_scheduler() &&
         std::get<0>(*result).second == target.driver.get_id());
}

template <class Sig, bool Common, class S>
void merged(S s, worker &target, parent_env parent) {
  static_assert(std::same_as<ex::completion_signatures_of_t<S, parent_env>,
                             ex::completion_signatures<Sig>>);
  static_assert(published<S, parent_env> == Common);
  static_assert(exact<S, Sig> == Common);
  if constexpr (Common) {
    auto expected = target.loop.get_scheduler();
    expect(channel(ex::get_env(s), parent) == expected);
    expect(ex::get_env(s).query(ex::signature_scheduler_t<Sig>{}, parent) ==
           expected);
    observe(std::move(s), target, parent);
  } else {
    static_assert(!reads_start<S>);
    auto nested = ex::let_value(
        std::move(s), [](auto &...) { return ex::read_env(probe{}); });
    auto result = ex::sync_wait(ex::write_env(std::move(nested), parent));
    expect(result && !std::get<0>(*result).start &&
           std::get<0>(*result).thread == target.driver.get_id());
  }
}

struct customize : ex::default_domain {
  template <class S, class E>
    requires std::same_as<ex::tag_of_t<S>, ex::select_t>
  static auto transform_sender(ex::start_t, S &&s, const E &) {
    static_assert(
        std::same_as<std::remove_cvref_t<decltype(s.template get<0>())>,
                     std::index_sequence<1, 0>>);
    return ex::just(99);
  }
};

struct redirect : ex::default_domain {
  template <class E>
  static auto transform_sender(ex::start_t, choice<evidence::common> s,
                               const E &) {
    s.attrs.b = s.attrs.a;
    return s;
  }
};
} // namespace

int main() {
  using namespace routing;
  using namespace boost::ut;
  "S1 projection forwards directly and composes"_test = [] {
    int i = 9, kept = 0, dropped = 0;
    int *seen = nullptr;
    auto direct = ex::connect(input{&i, &kept, &dropped}, sink{&seen});
    ex::start(direct);
    const int baseline = kept;
    expect(seen == &i && baseline == 1 && dropped == 0);
    seen = nullptr;
    kept = 0;
    auto projected = ex::select<1, 0>(input{&i, &kept, &dropped});
    static_assert(noexcept(ex::select<0>(input{})));
    static_assert(noexcept(ex::connect(std::move(projected), sink{&seen})));
    auto op = ex::connect(std::move(projected), sink{&seen});
    ex::start(op);
    expect(seen == &i && kept == baseline && dropped == 0);
    auto closure =
        ex::select<2, 0>() | ex::then([](int a, int b) { return a - b; });
    auto r = ex::sync_wait(ex::just(10, 20, 30) | closure);
    expect(r && std::get<0>(*r) == 20);
    expect(ex::sync_wait(ex::just(1, 2) | ex::select<>()).has_value());
  };

  "S2 only reachable value signatures constrain indices"_test = [] {
    static_assert(
        std::same_as<ex::completion_signatures_of_t<decltype(ex::select<>(
                         ex::just_error(7)))>,
                     ex::completion_signatures<ex::set_error_t(int)>>);
    auto stop = ex::select<1>(ex::just_stopped());
    auto error = ex::select<1>(ex::just_error(7));
    static_assert(std::same_as<ex::completion_signatures_of_t<decltype(stop)>,
                               ex::completion_signatures<ex::set_stopped_t()>>);
    static_assert(
        std::same_as<ex::completion_signatures_of_t<decltype(error)>,
                     ex::completion_signatures<ex::set_error_t(int)>>);
    auto s = ex::sync_wait(ex::upon_stopped(stop, [] { return true; }));
    auto e = ex::sync_wait(ex::upon_error(error, [](int i) { return i; }));
    expect(s && std::get<0>(*s));
    expect(e && std::get<0>(*e) == 7);
  };

  "S3 through S6 scheduler evidence survives precisely the proven projection"_test =
      [] {
        worker left, right, outer;
        auto a = left.loop.get_scheduler();
        auto b = right.loop.get_scheduler();
        auto parent =
            ex::prop{ex::get_start_scheduler, outer.loop.get_scheduler()};
        auto moved = ex::continues_on(ex::just(1, 2), b) | ex::select<0>();
        expect(channel(ex::get_env(moved), parent) == b);
        observe(std::move(moved), right, ex::prop{ex::get_start_scheduler, a});

        for (bool alt : {false, true}) {
          int calls = 0;
          auto &target = alt ? right : left;
          choice<evidence::separate> split{{a, b}, alt, &calls};
          auto distinct = ex::select<1>(split);
          static_assert(!published<decltype(distinct), parent_env>);
          auto attrs = ex::get_env(distinct);
          expect(attrs.query(ex::signature_scheduler_t<value(long)>{},
                             parent) == a);
          expect(attrs.query(ex::signature_scheduler_t<value(short)>{},
                             parent) == b);
          expect(calls == 0);
          observe(distinct, target, parent);
          merged<value(int), false>(ex::select<0>(split), target, parent);
          merged<value(), false>(ex::select<>(split), target, parent);
          split.attrs.a = b;
          merged<value(int), false>(ex::select<0>(split), right, parent);
          choice<evidence::common> common{{a, b}, alt, &calls};
          choice<evidence::group> group{{a, b}, alt, &calls};
          merged<value(int), true>(ex::select<0>(common), right, parent);
          merged<value(), true>(ex::select<>(group), right, parent);
          merged<value(int), true>(ex::select<0>(group), right, parent);
          auto partial = ex::select<1>(group);
          static_assert(!exact<decltype(partial), value(long)>);
          static_assert(!exact<decltype(partial), value(short)>);
          expect(channel(ex::get_env(partial), parent) == b);
          expect(calls == 7);
        }
      };

  "S7 transformed sites and channels"_test = [] {
    worker left, right;
    auto a = left.loop.get_scheduler();
    auto b = right.loop.get_scheduler();
    auto parent = ex::prop{ex::get_start_scheduler, a};
    int calls = 0;
    choice<evidence::common> child{{a, b}, true, &calls};
    auto nested = ex::starts_on(a, ex::starts_on(b, ex::just(1, 2)));
    auto packed = ex::into_variant(
        ex::select<1>(ex::write_env(nested, ex::prop{marker{}, 73})));
    expect(channel(ex::get_env(packed), parent) == b);
    observe(packed, right, parent);
    auto customized = ex::select<1, 0>(child) |
                      ex::write_env(ex::prop{ex::get_domain, customize{}});
    auto r = ex::sync_wait(std::move(customized));
    expect(r && std::get<0>(*r) == 99 && calls == 0);
    auto rewritten = ex::select<0>(child);
    auto domain = ex::prop{ex::get_domain, redirect{}};
    static_assert(!published<decltype(rewritten), decltype(domain)>);
    auto work = ex::write_env(std::move(rewritten), domain);
    static_assert(!reads_start<decltype(work)>);
    check(std::move(work), left, false);
    expect(calls == 1);
    auto error = ex::select<0>(source<false>{{a, b}, true});
    auto stopped = ex::select<0>(source<true>{{a, b}, true});
    expect(ex::get_completion_scheduler<ex::set_error_t>(ex::get_env(error),
                                                         parent) == b);
    expect(ex::get_completion_scheduler<ex::set_stopped_t>(ex::get_env(stopped),
                                                           parent) == b);
    auto recovered = ex::let_error(error, inspect_start{});
    auto resumed = ex::let_stopped(stopped, inspect_start{});
    auto read = [&](auto work) {
      auto r =
          ex::sync_wait_with_variant(ex::write_env(std::move(work), parent));
      expect(r && std::get<0>(std::get<std::tuple<scheduler>>(*r)) == b);
    };
    read(std::move(recovered));
    read(std::move(resumed));
    auto collision = ex::select<0>(routing::collision({{a, b}, true}));
    static_assert(!published<decltype(collision), parent_env>);
    check(collision, right, false);
  };
}
