#include "route-fixture.hpp"

using namespace routing;
using namespace boost::ut;

namespace {
using value = ex::set_value_t;
using one = ex::detail::shared_route<value(int)>;
using pair = ex::detail::shared_route<value(int), value(long)>;
using joined = ex::detail::shared_route<value(int), ex::set_stopped_t()>;
constexpr auto get = ex::get_completion_scheduler<value>;
const auto env = ex::prop{ex::get_stop_token, ex::never_stop_token{}};

enum class kind : unsigned char {
  single,
  multi,
  stop,
  partial,
  conflict,
  throwing,
  direct
};

template <kind K> struct proof {
  scheduler where;
  int *reads;

  template <class Group, class E>
    requires((K == kind::multi && std::same_as<Group, pair>) ||
             (K == kind::stop && std::same_as<Group, joined>) ||
             (K != kind::multi && K != kind::stop && std::same_as<Group, one>))
  const scheduler &shared_scheduler(Group, const E &) const
      noexcept(K != kind::throwing) {
    ++*reads;
    return where;
  }

  template <class E>
  auto query(ex::get_completion_scheduler_t<value>, const E &) const noexcept
    requires(K == kind::direct)
  {
    *reads += 10;
    return where;
  }

  template <class E>
  std::true_type query(ex::detail::route_conflict<value(int)>,
                       const E &) const noexcept
    requires(K == kind::conflict)
  {
    return {};
  }
};

template <kind K> struct work {
  using sender_concept = ex::sender_tag;
  proof<K> attrs;
  bool second = false;

  auto get_env() const noexcept { return attrs; }

  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    if constexpr (K == kind::multi || K == kind::partial)
      return ex::completion_signatures<value(int), value(long)>{};
    else if constexpr (K == kind::stop)
      return ex::completion_signatures<value(int), ex::set_stopped_t()>{};
    else
      return ex::completion_signatures<value(int)>{};
  }

  template <class R> struct deliver {
    using receiver_concept = ex::receiver_tag;
    R receiver;
    bool second;
    void set_value() && noexcept {
      if constexpr (K == kind::stop) {
        if (second)
          return ex::set_stopped(std::move(receiver));
      } else if constexpr (K == kind::multi || K == kind::partial) {
        if (second)
          return ex::set_value(std::move(receiver), 42L);
      }
      ex::set_value(std::move(receiver), 7);
    }
  };

  template <class R> auto connect(R r) && {
    return ex::connect(ex::schedule(attrs.where),
                       deliver<R>{std::move(r), second});
  }
};

struct retarget_tag {
  template <class S, class E>
  static auto transform_sender(ex::start_t, S s, const E &) {
    s.attrs.where = s.target;
    return s;
  }
};
struct retargeted {
  using sender_concept = ex::sender_tag;
  retarget_tag tag;
  proof<kind::single> attrs;
  scheduler target;
  auto get_env() const noexcept { return attrs; }
  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    return ex::completion_signatures<value(int)>{};
  }
  template <class R> auto connect(R r) && {
    return ex::connect(work<kind::single>{attrs}, std::move(r));
  }
};

struct replace_child : ex::default_domain {
  template <class E>
  static auto transform_sender(ex::start_t, work<kind::single>, const E &) {
    return ex::just(52);
  }
};

struct replace_lvalue : ex::default_domain {
  template <class E>
  static auto transform_sender(ex::start_t, work<kind::single> &, const E &) {
    return ex::just(53);
  }
};

template <class Domain = replace_child, class S> void replaced(const S &s) {
  auto e = ex::prop{ex::get_domain, Domain{}};
  static_assert(ex::sender_in<S, decltype(e)>);
  expect(!requires { get(ex::get_env(s), e); });
}

template <class S>
void verify(const S &s, scheduler expected, int &reads, int count = 1) {
  static_assert(ex::sender_in<S, decltype(env)>);
  reads = 0;
  if constexpr (requires { get(ex::get_env(s), env); }) {
    static_assert(noexcept(get(ex::get_env(s), env)));
    static_assert(std::same_as<decltype(get(ex::get_env(s), env)), scheduler>);
    auto result = get(ex::get_env(s), env);
    expect(result == expected);
    expect(reads == count);
  } else {
    expect(false);
  }
}

template <class S> void absent(const S &s) {
  static_assert(ex::sender_in<S, decltype(env)>);
  expect(!requires { get(ex::get_env(s), env); });
}
} // namespace

int main() {
  "only the complete inverse image proves both alternatives"_test = [] {
    worker launch, delivery;
    int reads = 0;
    auto a = launch.loop.get_scheduler();
    auto b = delivery.loop.get_scheduler();
    for (bool second : {false, true}) {
      work<kind::multi> child{{b, &reads}, second};
      absent(child);
      verify(ex::into_variant(child), b, reads);
      auto launched = ex::starts_on(a, child);
      verify(launched, b, reads);
      []<class Attr>(const Attr &attrs) {
        expect(!requires {
          attrs.query(ex::signature_scheduler_t<value(int)>{}, env);
        });
      }(ex::get_env(launched));
      verify(ex::into_variant(ex::starts_on(a, child)), b, reads);
      check(ex::into_variant(child), delivery, true);
    }
  };

  "singleton and optional stop routes use owned snapshots"_test = [] {
    worker launch, delivery;
    int reads = 0;
    auto b = delivery.loop.get_scheduler();
    work<kind::single> child{{b, &reads}};
    absent(child);
    verify(ex::into_variant(child), b, reads);
    verify(ex::stopped_as_optional(child), b, reads);
    for (bool stop : {false, true}) {
      work<kind::stop> source{{b, &reads}, stop};
      auto launched = ex::starts_on(launch.loop.get_scheduler(), source);
      absent(launched);
      auto outer = ex::stopped_as_optional(launched);
      verify(outer, b, reads);
      check(std::move(outer), delivery, true);
      auto packed = ex::stopped_as_optional(source);
      verify(packed, b, reads);
      auto r = ex::sync_wait(std::move(packed));
      expect(r && std::get<0>(*r).has_value() == !stop);
    }
  };

  "a user tag can change the resource without changing type"_test = [] {
    worker launch, original, delivery;
    int reads = 0;
    retargeted child{{},
                     {original.loop.get_scheduler(), &reads},
                     delivery.loop.get_scheduler()};
    static_assert(std::same_as<ex::tag_of_t<retargeted>, retarget_tag>);
    auto packed = ex::into_variant(child);
    absent(packed);
    absent(ex::starts_on(launch.loop.get_scheduler(), child));
    expect(reads == 0);
    auto observed = ex::then(std::move(packed),
                             [](auto) { return std::this_thread::get_id(); });
    auto r = ex::sync_wait(std::move(observed));
    expect(r && std::get<0>(*r) == delivery.driver.get_id());
  };

  "a rewritten child cannot donate its old internal proof"_test = [] {
    ex::run_loop loop;
    int reads = 0;
    work<kind::single> child{{loop.get_scheduler(), &reads}};
    replaced(ex::into_variant(child));
    replaced(ex::stopped_as_optional(child));
    replaced<replace_lvalue>(ex::into_variant(child));
    replaced<replace_lvalue>(ex::stopped_as_optional(child));
    expect(reads == 0);
  };

  "Flow recovery joins values and errors on the transfer resource"_test = [] {
    worker launch, delivery;
    auto a = launch.loop.get_scheduler();
    auto b = delivery.loop.get_scheduler();
    for (bool second : {false, true}) {
      auto moved = ex::continues_on(branch{{a, b}, second}, b);
      auto values =
          ex::upon_error(std::move(moved), [](auto) noexcept { return 42L; });
      absent(values);
      auto packed = ex::into_variant(std::move(values));
      int reads = 0;
      verify(packed, b, reads, 0);
      check(std::move(packed), delivery, true);
    }
  };

  "a public query wins over the internal proof"_test = [] {
    ex::run_loop loop;
    int reads = 0;
    auto q = loop.get_scheduler();
    work<kind::direct> child{{q, &reads}};
    verify(ex::into_variant(child), q, reads, 10);
    verify(ex::stopped_as_optional(child), q, reads, 10);
  };

  "partial, conflicting and throwing proofs stay hidden"_test = [] {
    ex::run_loop loop;
    int reads = 0;
    auto q = loop.get_scheduler();
    absent(ex::starts_on(q, work<kind::partial>{{q, &reads}}));
    absent(ex::starts_on(q, work<kind::conflict>{{q, &reads}}));
    absent(ex::starts_on(q, work<kind::throwing>{{q, &reads}}));
    absent(ex::into_variant(work<kind::partial>{{q, &reads}}));
    absent(ex::into_variant(work<kind::conflict>{{q, &reads}}));
    absent(ex::stopped_as_optional(work<kind::throwing>{{q, &reads}}));
    expect(reads == 0);
  };
}
