#include <coroutine>
#include <exception>

struct item {
  bool await_ready() const noexcept { return true; }
  void await_suspend(std::coroutine_handle<>) const noexcept {}
  int await_resume() const noexcept { return 1; }
};
struct task {
  struct promise_type final {
    task get_return_object() noexcept { return {}; }
    std::suspend_never initial_suspend() noexcept { return {}; }
    std::suspend_never final_suspend() noexcept { return {}; }
    void return_void() noexcept {}
    void unhandled_exception() noexcept { std::terminate(); }
#if CASE == 1
    item await_transform(item v) noexcept { return v; }
#elif CASE == 2
    item await_transform(item) = delete;
#elif CASE == 3
  private:
    item await_transform(item);
#elif CASE == 4
    item await_transform(int);
#elif CASE == 5
    template <class T>
      requires(sizeof(T) == 0)
    item await_transform(T);
#endif
  };
};
task use(int &result) { result = co_await item{}; }
int main() {
  int value = 0;
  use(value);

  return value != 1;
}
