#include <cstdio>
#include <flow/execution.hpp>

namespace {
namespace ex = flow::execution;

int moves;
int live;

// Track reference-bound default arguments independently of the ABI's
// destruction point for by-value parameters.
struct guard {
  guard() noexcept { ++live; }
  ~guard() { --live; }
};

struct sender {
  using sender_concept = ex::sender_tag;
  using completion_signatures = ex::completion_signatures<ex::set_value_t()>;
};

template <int I, bool Safe> struct stage : sender {
  stage() = default;
  stage(stage &&) noexcept(Safe) { ++moves; }
  ~stage() {}
};

struct done : sender {
  int moves, guards;
};

template <bool Safe> struct seed : sender {};

struct domain {
  template <bool Safe>
  stage<1, Safe> transform_sender(ex::start_t, const seed<Safe> &, const auto &,
                                  const guard & = {}) const noexcept {
    return {};
  }
  template <int I, bool Safe>
    requires(I < 32)
  stage<I + 1, Safe> transform_sender(ex::start_t, stage<I, Safe>, const auto &,
                                      const guard & = {}) const noexcept {
    return {};
  }
  template <bool Safe>
  done transform_sender(ex::start_t, stage<32, Safe>, const auto &,
                        const guard & = {}) const noexcept {
    return {{}, moves, live};
  }
  done transform_sender(ex::start_t, done d, const auto &) const noexcept {
    return d;
  }
};

struct env {
  domain query(ex::get_domain_t) const noexcept { return {}; }
};

template <bool Safe> bool check() {
  const env e{};

  static_assert(ex::sender<seed<Safe>> && ex::sender<done>);

  // One completion call, 32 stages, observation and the final fixed point.
#define CALL(x) domain().transform_sender(ex::start_t(), x, e)
#define FOUR(x) CALL(CALL(CALL(CALL(x))))
#define BLOCK(x) FOUR(FOUR(FOUR(FOUR(x))))
  using initial = seed<Safe>;

  static_assert(noexcept(ex::transform_sender(initial{}, e)));

  moves = 0;
  auto literal = CALL(CALL(BLOCK(BLOCK(ex::default_domain().transform_sender(
      ex::set_value_t(), initial{}, e)))));
#undef BLOCK
#undef FOUR
#undef CALL
  const int after = live;

  moves = 0;
  auto actual = ex::transform_sender(initial{}, e);
  std::printf("safe=%d literal=%d/%d actual=%d/%d after=%d/%d\n", Safe,
              literal.moves, literal.guards, actual.moves, actual.guards, after,
              live);

  return literal.moves == 0 && literal.guards == 33 && after == 0 &&
         actual.moves == literal.moves && actual.guards == literal.guards &&
         live == 0;
}
} // namespace

int main() {
  const bool nonthrowing = check<true>();

  const bool potentially_throwing = check<false>();

  return nonthrowing && potentially_throwing ? 0 : 1;
}
