#include <boost/ut.hpp>
#include <flow/execution/extensions.hpp>
#include <flow/execution/hosted.hpp>

#include <atomic>
#include <chrono>
#include <concepts>
#include <exception>
#include <memory>
#include <tuple>
#include <utility>

namespace {
namespace ex = flow::execution;
struct tick {
  using receiver_concept = ex::receiver_tag;
  int *count;
  void *next = nullptr;
  void (*post)(void *) = nullptr;
  void set_value() && noexcept {
    ++*count;
    if (post)
      post(next);
  }
  template <class E> void set_error(E &&) && noexcept { *count = -10; }
  void set_stopped() && noexcept { *count = -20; }
};
template <class Op> tick chain(int &count, Op &next) {
  return {&count, &next, [](void *p) { ex::start(*static_cast<Op *>(p)); }};
}

struct cancellable_tick : tick {
  ex::inplace_stop_token token;
  auto get_env() const noexcept { return ex::prop{ex::get_stop_token, token}; }
};

struct failed_resume {};
struct bad_connection {
  using sender_concept = ex::sender_tag;
  int *calls;
  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    return ex::completion_signatures<ex::set_value_t()>{};
  }
  template <class R>
  auto connect(R r) && -> decltype(ex::connect(ex::just(), std::move(r))) {
    ++*calls;
    throw failed_resume{};
  }
};
struct throwing_scheduler {
  using scheduler_concept = ex::scheduler_tag;
  int *calls;
  bool operator==(const throwing_scheduler &) const noexcept = default;
  auto query(ex::get_forward_progress_guarantee_t) const noexcept {
    return ex::forward_progress_guarantee::weakly_parallel;
  }
  auto schedule() const -> decltype(ex::just()) {
    ++*calls;
    throw failed_resume{};
  }
};
struct connect_scheduler : throwing_scheduler {
  auto schedule() const noexcept { return bad_connection{calls}; }
};
struct fallible_scheduler : throwing_scheduler {
  auto schedule() const noexcept { return ex::just_error(1); }
};
using fallible_env = ex::prop<ex::get_start_scheduler_t, fallible_scheduler>;
static_assert(ex::scheduler<fallible_scheduler>);
static_assert(!ex::sender_in<decltype(ex::affine(ex::just())), fallible_env>);

template <class Sch> struct task_env {
  using start_scheduler_type = Sch;
};
template <class Sch>
ex::task<int, task_env<Sch>> resume(int &entered, std::shared_ptr<int> frame) {
  ++*frame;
  ++entered;
  co_await ex::just();
  ++entered;
  co_return 42;
}

template <class S>
concept has_site = requires(const S &s) {
  ex::get_completion_scheduler<ex::set_value_t>(ex::get_env(s), ex::env<>{});
};
template <class Sch> struct subscriber {
  using receiver_concept = ex::receiver_tag;
  Sch expected;
  int *done;
  int *items;
  bool *correct;
  template <class S> auto set_next(S item) {
    const auto &view = std::as_const(item);
    if constexpr (std::same_as<Sch, std::nullptr_t>) {
      static_assert(!has_site<S>);
      *correct = !has_site<decltype(view)>;
    } else {
      *correct = ex::get_completion_scheduler<ex::set_value_t>(
                     ex::get_env(view), ex::env<>{}) == expected;
    }
    return std::move(item) | ex::then([n = items]() noexcept { ++*n; });
  }
  void set_value() && noexcept { ++*done; }
  template <class E> void set_error(E &&) && noexcept { *done = -10; }
  void set_stopped() && noexcept { *done = -20; }
};
} // namespace

int main() {
  using namespace boost::ut;
  "R1 due timer precedes work reposted after the deadline"_test = [] {
    ex::manual_execution_context ctx;
    auto s = ctx.get_scheduler();
    int timer = 0, work = 0, cancelled = 0, last = 0, rejected = 0;
    ex::inplace_stop_source source;
    const auto deadline = ctx.now() + std::chrono::milliseconds(1);
    auto due = ex::connect(s.schedule_after(std::chrono::milliseconds(1)),
                           tick{&timer});
    auto stop = ex::connect(s.schedule_at(deadline),
                            cancellable_tick{{&cancelled}, source.get_token()});
    auto end = ex::connect(s.schedule_at(deadline), tick{&last});
    auto third = ex::connect(ex::schedule(s), tick{&work});
    auto second = ex::connect(ex::schedule(s), chain(work, third));
    auto first = ex::connect(ex::schedule(s), chain(work, second));
    ex::start(due);
    ex::start(stop);
    ex::start(end);
    ex::start(first);
    expect(ctx.run_one() && work == 1 && timer == 0);
    expect(ctx.advance_by(std::chrono::milliseconds(1)));
    source.request_stop();
    expect(ctx.run_some(2) == 2 && timer == 1 && work == 2 && !cancelled &&
           !last);
    ctx.finish();
    auto closed = ex::connect(ex::schedule(s), tick{&rejected});
    ex::start(closed);
    expect(rejected == -20);
    expect(ctx.run_one() && cancelled == -20 && !last && work == 2);
    expect(ctx.run_one() && last == 1 && work == 2);
    ctx.run_until_idle();
    expect(timer == 1 && work == 3 && !ctx.run_one());
  };
  "R2 failure constructing the coroutine return schedule reaches the caller"_test =
      [] {
        auto verify = []<class Sch>() {
          int calls = 0, entered = 0;
          bool caught = false;
          auto frame = std::make_shared<int>(0);
          try {
            auto s =
                ex::write_env(resume<Sch>(entered, frame),
                              ex::prop{ex::get_start_scheduler, Sch{&calls}});
            (void)ex::sync_wait(std::move(s));
          } catch (const failed_resume &) {
            caught = true;
          }
          expect(caught && calls == 1 && entered == 1);
          expect(*frame == 1 && frame.use_count() == 1);
        };
        verify.template operator()<throwing_scheduler>();
        verify.template operator()<connect_scheduler>();
      };
  "R3 const queries through bulk and a transformed sequence item"_test = [] {
    ex::manual_execution_context ctx;
    const auto s = ctx.get_scheduler();
    int count = 0, items = 0, done = 0;
    bool correct = false;
    auto bulk = ex::bulk(ex::schedule(s), ex::seq, 4,
                         [&count](int) noexcept { ++count; });
    const auto &view = std::as_const(bulk);
    expect(ex::get_completion_scheduler<ex::set_value_t>(ex::get_env(view),
                                                         ex::env<>{}) == s);
    auto seq =
        ex::transform_each(ex::sequence_one(std::move(bulk)), []() noexcept {});
    auto op =
        ex::subscribe(std::move(seq), subscriber{s, &done, &items, &correct});
    ex::start(op);
    ctx.run_until_idle();
    expect(correct && count == 4 && items == 1 && done == 1);
  };

  "R4 parallel domain lowering and const item queries"_test = [] {
    ex::task_scheduler scheduler{ex::inline_scheduler{}};
    std::atomic<int> count{};
    auto bulk = ex::bulk(ex::schedule(scheduler), ex::par, 8,
                         [&](int) noexcept { ++count; });
    using actual = decltype(ex::transform_sender(std::move(bulk), ex::env<>{}));
    static_assert(
        std::same_as<
            ex::tag_of_t<actual>,
            ex::detail::parallel_bulk_tag<ex::detail::bulk_form::chunked>>);
    expect(ex::get_completion_scheduler<ex::set_value_t>(
               ex::get_env(std::as_const(bulk)), ex::env<>{}) == scheduler);
    auto seq =
        ex::transform_each(ex::sequence_one(std::move(bulk)), []() noexcept {});
    int items = 0, done = 0;
    bool correct = false;
    auto op = ex::subscribe(std::move(seq),
                            subscriber{scheduler, &done, &items, &correct});
    ex::start(op);
    expect(correct && count.load() == 8 && items == 1 && done == 1);
  };
  "R5 synchronous bulk and item have no invented site"_test = [] {
    int count = 0, items = 0, done = 0;
    bool correct = false;
    auto bulk =
        ex::bulk(ex::just(), ex::seq, 2, [&](int) noexcept { ++count; });
    static_assert(!has_site<decltype(bulk)>);
    auto seq =
        ex::transform_each(ex::sequence_one(std::move(bulk)), []() noexcept {});
    auto op = ex::subscribe(std::move(seq),
                            subscriber{nullptr, &done, &items, &correct});
    ex::start(op);
    expect(correct && count == 2 && items == 1 && done == 1);
  };
}
