#pragma once
#include <oracles/trace.hpp>
#include <type_traits>
#include <utility>
namespace common_oracles {
// A provider contributes public tags/queries and the actual transform_sender
// only.
template <class P, int N, bool ThrowCalls = false, bool Immovable = false,
          bool Borrow = false, bool ConstResult = false, bool MoveThrow = false,
          bool Guards = false, bool ThrowDefault = false>
struct chain {
  using value_tag = typename P::value_tag;
  using start_tag = typename P::start_tag;
  static constexpr int transitions = N;
  static constexpr int evaluation_calls = N + 3;
  struct environment;
  template <int I> struct domain;
  struct start_domain;
  struct finished {
    using sender_concept = typename P::sender_tag;
    trace *state;
    int result;
  };
  struct seed {
    using sender_concept = typename P::sender_tag;
    trace *state;
    auto get_env() const noexcept {
      return typename P::template attributes<domain<0>>{};
    }
  };
  template <int I> struct node {
    using sender_concept = typename P::sender_tag;
    static constexpr int index = I;
    trace *state;
    int id;
    explicit node(trace *t) noexcept : state(t), id(++t->next_id) {
      ++state->live[I];
      state->record(event_kind::node_ctor, I, id);
    }
    node(const node &other)
      requires(!Immovable)
        : state(other.state), id(++state->next_id) {
      ++state->copies;
      ++state->live[I];
      state->record(event_kind::node_copy, I, id);
    }
    node(const node &)
      requires Immovable
    = delete;
    node(node &&other) noexcept(!MoveThrow)
      requires(!Immovable)
        : state(other.state), id(++state->next_id) {
      ++state->moves;
      ++state->live[I];
      state->record(event_kind::node_move, I, id);
    }
    node(node &&)
      requires Immovable
    = delete;
    ~node() {
      state->record(event_kind::node_dtor, I, id);
      --state->live[I];
    }
    auto get_env() const noexcept {
      return typename P::template attributes<domain<I>>{};
    }
  };
  template <int I>
  using produced = std::conditional_t<ConstResult, const node<I>, node<I>>;
  struct environment {
    trace *state;
    start_domain query(typename P::domain_query) const noexcept {
      return start_domain{};
    }
  };
  template <int I> struct domain {
    domain(const guard<1000 + I, Guards> & = {}) noexcept {
      active->record(event_kind::domain_ctor, I);
    }
    domain(const domain &) = delete;
    domain(domain &&) = delete;
    ~domain() { active->record(event_kind::domain_dtor, I); }
    void transform_sender() = delete;
    produced<1>
    transform_sender(typename P::value_tag, const seed &source,
                     const environment &env,
                     const guard<2000, Guards, ThrowDefault> & = {}) const
        noexcept(!ThrowCalls)
      requires(I == 0)
    {
      env.state->record(event_kind::call, I);
      if constexpr (ThrowCalls)
        if (env.state->fail_call == I)
          throw expected_failure{};

      return node<1>(source.state);
    }
    template <class Input>
      requires(I > 0 && I < N && Input::index == I)
    produced<I + 1>
    transform_sender(typename P::value_tag, Input input, const environment &env,
                     const guard<2000 + I, Guards, ThrowDefault> & = {}) const
        noexcept(!ThrowCalls) {
      env.state->record(event_kind::call, I, input.id);
      if constexpr (ThrowCalls)
        if (env.state->fail_call == I)
          throw expected_failure{};

      return node<I + 1>(input.state);
    }
    decltype(auto)
    transform_sender(typename P::value_tag, const node<N> &input,
                     const environment &env,
                     const guard<2000 + N, Guards, ThrowDefault> & = {}) const
        noexcept(!ThrowCalls)
      requires(I == N)
    {
      env.state->record(event_kind::call, I, input.id);
      if constexpr (ThrowCalls)
        if (env.state->fail_call == I)
          throw expected_failure{};
      if constexpr (Borrow)
        return (input);
      else
        return node<N>(input.state);
    }
  };
  struct start_domain {
    // The public start-domain query requires nonthrowing construction.
    start_domain(const guard<3000, Guards> & = {}) noexcept {
      active->record(event_kind::domain_ctor, N + 1);
    }
    start_domain(const start_domain &) = delete;
    start_domain(start_domain &&) = delete;
    ~start_domain() { active->record(event_kind::domain_dtor, N + 1); }
    finished transform_sender(typename P::start_tag, const node<N> &input,
                              const environment &env,
                              const guard<4000, Guards> & = {}) const
        noexcept(!ThrowCalls) {
      env.state->record(event_kind::call, N + 1, input.id);
      env.state->record(event_kind::observe, 1, env.state->live[1]);
      env.state->record(event_kind::observe, 2, env.state->guards);
      if constexpr (ThrowCalls)
        if (env.state->fail_call == N + 1)
          throw expected_failure{};

      return {input.state, 42};
    }
    finished transform_sender(typename P::start_tag, finished input,
                              const environment &env,
                              const guard<4001, Guards> & = {}) const
        noexcept(!ThrowCalls) {
      env.state->record(event_kind::call, N + 2);
      if constexpr (ThrowCalls)
        if (env.state->fail_call == N + 2)
          throw expected_failure{};

      return input;
    }
  };
};

template <class P> struct identity {
  static constexpr int transitions = 0;
  static constexpr int evaluation_calls = 2;
  using environment = typename P::empty_env;
  struct seed {
    using sender_concept = typename P::sender_tag;
    trace *state;
    auto get_env() const noexcept { return typename P::empty_env{}; }
  };
};
} // namespace common_oracles
