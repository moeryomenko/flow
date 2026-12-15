#include <coroutine>
#include <exception>

namespace mixed_native {

struct awaiter {
  bool await_ready() & noexcept { return true; }
  void await_suspend(std::coroutine_handle<>) & noexcept {}
  void await_resume() & noexcept {}
};

struct member_base {
  awaiter operator co_await() && noexcept { return {}; }
};

struct other_member_base {
  awaiter operator co_await() && noexcept { return {}; }
};

struct adl_base {};
struct other_adl_base {};

#if defined(EQUAL_RANK)
struct operand {
  awaiter operator co_await() && noexcept { return {}; }
  friend awaiter operator co_await(operand &&) noexcept { return {}; }
};
#elif defined(DELETED_MEMBER)
struct operand {
  awaiter operator co_await() && = delete;
  friend awaiter operator co_await(const operand &) noexcept { return {}; }
};
#elif defined(DELETED_ADL)
struct operand {
  awaiter operator co_await() const & noexcept { return {}; }
  friend awaiter operator co_await(operand &&) = delete;
};
#elif defined(DELETED_ONLY)
struct operand : awaiter {
  awaiter operator co_await() && = delete;
};
#elif defined(PRIVATE_MEMBER)
class operand {
  awaiter operator co_await() && noexcept { return {}; }
  friend awaiter operator co_await(const operand &) noexcept { return {}; }
};
#elif defined(INVALID_WINNER)
struct operand {
  awaiter operator co_await() const & noexcept { return {}; }
  friend int operator co_await(operand &&) noexcept { return 0; }
};
#elif defined(AMBIGUOUS_MEMBER)
struct operand : member_base, other_member_base, awaiter {};
#elif defined(AMBIGUOUS_INHERITED)
struct operand : member_base, other_member_base, awaiter {
  using member_base::operator co_await;
  using other_member_base::operator co_await;
};
#else
#if defined(AMBIGUOUS_ADL)
using adl_fallback = awaiter;
#else
struct adl_fallback {};
#endif
struct operand : adl_base, other_adl_base, adl_fallback {
  friend awaiter operator co_await(adl_base &&) noexcept { return {}; }
  friend awaiter operator co_await(other_adl_base &&) noexcept { return {}; }
#if !defined(AMBIGUOUS_ADL)
  awaiter operator co_await() && noexcept { return {}; }
#endif
};
#endif

struct coroutine {
  struct promise_type {
    coroutine get_return_object() noexcept { return {}; }
    std::suspend_never initial_suspend() noexcept { return {}; }
    std::suspend_never final_suspend() noexcept { return {}; }
    void return_void() noexcept {}
    [[noreturn]] void unhandled_exception() noexcept { std::terminate(); }
#if defined(INVALID_TRANSFORM)
    void await_transform(int) noexcept {}
#endif
  };
};

coroutine await_operand() { co_await operand{}; }

} // namespace mixed_native
