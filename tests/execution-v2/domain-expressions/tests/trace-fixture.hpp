#pragma once
#include <array>
#include <cstddef>
#include <exception>
#include <type_traits>
#include <utility>

#if defined(FLOW_DOMAIN_PUBLIC)
#include <flow/execution.hpp>
namespace domain_cases {
namespace ex = flow::execution;
using value_tag = ex::set_value_t;
using start_tag = ex::start_t;
using sender_marker = ex::sender_tag;
template <class D> struct attributes {
  D query(ex::get_completion_domain_t<>) const noexcept { return {}; }
};
} // namespace domain_cases
#else
// Ordinary test functors/tags for the historical expression control. This lane
// never supplies replacement Flow headers or claims to test public Flow CPOs.
namespace domain_cases {
struct value_tag {};
struct start_tag {};
struct sender_marker {};
template <class D> struct attributes {};
} // namespace domain_cases
#endif

namespace domain_cases {
enum class kind {
  domain_construct,
  domain_destroy,
  node_construct,
  node_move,
  node_destroy,
  call,
  observed,
  finish,
  caught
};
struct event {
  kind type{};
  int stage{};
  int id{};
  bool operator==(const event &) const = default;
};
struct trace {
  std::array<event, 2048> events{};
  std::array<int, 128> live{};
  int used = 0;
  int next_id = 0;
  int moves = 0;
  int fail_domain = -1;
  int fail_call = -1;
  bool threw = false;
  void record(kind type, int stage, int id = 0) noexcept {
    if (used == static_cast<int>(events.size()))
      std::terminate();

    events[static_cast<std::size_t>(used++)] = {type, stage, id};
  }
  bool same_events(const trace &other) const noexcept {
    if (used != other.used)
      return false;
    for (int i = 0; i != used; ++i)
      if (events[static_cast<std::size_t>(i)] !=
          other.events[static_cast<std::size_t>(i)])
        return false;

    return true;
  }
};
inline thread_local trace *active = nullptr;
struct expected_failure : std::exception {};

// N is the final completion-domain index. Domains 1..N-1 are overloaded,
// templated by-value consumers. Every intermediate has a distinct type.
template <int N, bool Throwing = false, bool Immovable = false>
struct scenario {
  struct environment;
  template <int I> struct domain;
  struct start_domain;
  struct finished {
    using sender_concept = sender_marker;
    trace *state;
    int result;
  };
  struct seed {
    using sender_concept = sender_marker;
    trace *state;
    auto get_env() const noexcept { return attributes<domain<0>>{}; }
  };
  template <int I> struct node {
    using sender_concept = sender_marker;
    static constexpr int index = I;
    trace *state;
    int id;
    explicit node(trace *t) noexcept : state(t), id(++t->next_id) {
      ++state->live[I];
      state->record(kind::node_construct, I, id);
    }
    node(const node &) = delete;
    node(node &&other) noexcept
      requires(!Immovable)
        : state(other.state), id(++state->next_id) {
      ++state->moves;
      ++state->live[I];
      state->record(kind::node_move, I, id);
    }
    node(node &&)
      requires Immovable
    = delete;
    ~node() {
      state->record(kind::node_destroy, I, id);
      --state->live[I];
    }
    auto get_env() const noexcept { return attributes<domain<I>>{}; }
  };
  struct environment {
    trace *state;
#if defined(FLOW_DOMAIN_PUBLIC)
    start_domain query(ex::get_domain_t) const noexcept { return {}; }
#endif
  };
  template <int I> struct domain {
    domain() noexcept(!Throwing) {
      active->record(kind::domain_construct, I);
      if constexpr (Throwing)
        if (active->fail_domain == I)
          throw expected_failure{};
    }
    domain(const domain &) = delete;
    domain(domain &&) = delete;
    ~domain() { active->record(kind::domain_destroy, I); }
    void transform_sender() = delete; // makes the member name an overload set

    node<1> transform_sender(value_tag, const seed &input,
                             const environment &env) const noexcept(!Throwing)
      requires(I == 0)
    {
      env.state->record(kind::call, I);
      if constexpr (Throwing)
        if (env.state->fail_call == I)
          throw expected_failure{};

      return node<1>(input.state);
    }
    template <class Input>
      requires(I > 0 && I < N && Input::index == I)
    node<I + 1> transform_sender(value_tag, Input input,
                                 const environment &env) const
        noexcept(!Throwing) {
      env.state->record(kind::call, I, input.id);
      if constexpr (Throwing)
        if (env.state->fail_call == I)
          throw expected_failure{};

      return node<I + 1>(input.state);
    }
    const node<N> &transform_sender(value_tag, const node<N> &input,
                                    const environment &env) const
        noexcept(!Throwing)
      requires(I == N)
    {
      env.state->record(kind::call, I, input.id);
      if constexpr (Throwing)
        if (env.state->fail_call == I)
          throw expected_failure{};

      return input; // a real borrow crossing the completion -> start boundary
    }
  };
  struct start_domain {
    // get_domain(env) requires nonthrowing default construction.
#if defined(FLOW_DOMAIN_PUBLIC)
    static constexpr bool throwing_start = false;
#else
    static constexpr bool throwing_start = Throwing;
#endif
    start_domain() noexcept(!throwing_start) {
      active->record(kind::domain_construct, N + 1);
      if constexpr (throwing_start)
        if (active->fail_domain == N + 1)
          throw expected_failure{};
    }
    start_domain(const start_domain &) = delete;
    start_domain(start_domain &&) = delete;
    ~start_domain() { active->record(kind::domain_destroy, N + 1); }
    finished transform_sender(start_tag, const node<N> &input,
                              const environment &env) const
        noexcept(!Throwing) {
      env.state->record(kind::call, N + 1, input.id);
      // Record observation, not an assumption about a compiler's permitted
      // parameter-destruction choice. Compare with its own literal expression.
      env.state->record(kind::observed, 1, env.state->live[1]);
      if constexpr (Throwing)
        if (env.state->fail_call == N + 1)
          throw expected_failure{};

      return {input.state, 42};
    }
    finished transform_sender(start_tag, finished input,
                              const environment &env) const
        noexcept(!Throwing) {
      env.state->record(kind::call, N + 2);
      if constexpr (Throwing)
        if (env.state->fail_call == N + 2)
          throw expected_failure{};

      return input;
    }
  };
};

template <class S, int I> struct completion_step {
  using domain = typename S::template domain<I>;
  using tag = value_tag;
};
template <class S> struct start_step {
  using domain = typename S::start_domain;
  using tag = start_tag;
};

// The oracle below is generated test source: ordinary literal nested calls.
// It never shares a producer lambda, evaluator or forwarding utility with the
// candidate. It includes both the completion and start fixed-point steps.
#include "literal-expressions.inc"

template <class Invoke>
trace run(Invoke invoke, int fail_call = -1, int fail_domain = -1) {
  trace result;

  result.fail_call = fail_call;
  result.fail_domain = fail_domain;
  active = &result;
  try {
    invoke(result);
    result.record(kind::finish, 42);
  } catch (const expected_failure &) {
    result.threw = true;

    result.record(kind::caught, 0);
  }

  active = nullptr;

  return result;
}
} // namespace domain_cases
