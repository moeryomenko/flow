#pragma once
#include <atomic>
#include <flow/execution/extensions.hpp>
#include <memory>
#include <optional>
#include <stop_token>
#include <utility>

#include <cstdint>
#include <mutex>
#include <vector>

namespace test_support {
namespace ex = flow::execution;
template <class... V>
using channels = ex::completion_signatures<ex::set_value_t(V...),
                                           ex::set_error_t(std::exception_ptr),
                                           ex::set_stopped_t()>;

struct tracked_item {
  std::shared_ptr<std::atomic<int>> live;
  int value;
  tracked_item(std::shared_ptr<std::atomic<int>> n, int v) noexcept
      : live(std::move(n)), value(v) {
    ++*live;
  }
  tracked_item(const tracked_item &) = delete;
  tracked_item(tracked_item &&x) noexcept
      : live(std::move(x.live)), value(x.value) {}
  ~tracked_item() {
    if (live)
      --*live;
  }
};

template <class Item> struct inline_next {
  using sender_concept = ex::sender_tag;
  std::optional<Item> value;
  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    return channels<std::optional<Item>>{};
  }
  template <class R> struct operation {
    using operation_state_concept = ex::operation_state_tag;
    std::optional<Item> value;
    R receiver;
    operation(std::optional<Item> v, R r)
        : value(std::move(v)), receiver(std::move(r)) {}
    operation(operation &&) = delete;
    void start() & noexcept {
      ex::set_value(std::move(receiver), std::move(value));
    }
  };
  template <class R> auto connect(R r) && {
    return operation<R>{std::move(value), std::move(r)};
  }
};

struct inline_process {
  using sender_concept = ex::sender_tag;
  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    return channels<>{};
  }
  template <class R> struct operation {
    using operation_state_concept = ex::operation_state_tag;
    R receiver;
    explicit operation(R r) : receiver(std::move(r)) {}
    operation(operation &&) = delete;
    inline static thread_local int depth{};
    void start() & noexcept {
      if (++depth != 1)
        std::terminate();

      ex::set_value(std::move(receiver));
      --depth;
    }
  };
  template <class R> auto connect(R r) && { return operation<R>{std::move(r)}; }
};

struct failing_next {
  using sender_concept = ex::sender_tag;
  bool throw_connect;
  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    return channels<std::optional<int>>{};
  }
  template <class R> struct operation {
    using operation_state_concept = ex::operation_state_tag;
    R receiver;
    void start() & noexcept {
      ex::set_error(std::move(receiver), std::exception_ptr{});
    }
  };
  template <class R> auto connect(R r) && -> operation<R> {
    if (throw_connect)
      throw std::runtime_error("source connect");

    return {std::move(r)};
  }
};

struct failing_process {
  using sender_concept = ex::sender_tag;
  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    return channels<>{};
  }
  template <class R> auto connect(R r) && -> inline_process::operation<R> {
    (void)r;
    throw std::runtime_error("process connect");
  }
};

// Each pending operation occupies one preallocated entry. Taking an entry
// detaches it before invoking a receiver, which may destroy the operation.
class completion_gate {
  struct entry {
    void *op{};
    void (*finish)(void *, bool) noexcept {};
  };
  std::mutex mutex_;
  std::vector<entry> entries_;

public:
  explicit completion_gate(std::size_t n = 64) : entries_(n) {}
  void add(void *op, void (*finish)(void *, bool) noexcept) noexcept {
    std::lock_guard lock(mutex_);

    for (auto &x : entries_)
      if (!x.op) {
        x = {op, finish};
        return;
      }

    std::terminate();
  }
  bool complete_one(bool error = false) noexcept {
    entry selected;
    {
      std::lock_guard lock(mutex_);

      for (auto &x : entries_)
        if (x.op) {
          selected = std::exchange(x, {});
          break;
        }
    }

    if (!selected.op)
      return false;

    selected.finish(selected.op, error);

    return true;
  }
  std::size_t pending() {
    std::lock_guard lock(mutex_);

    std::size_t count = 0;
    for (const auto &x : entries_)
      count += x.op != nullptr;

    return count;
  }
};

struct gated_next {
  using sender_concept = ex::sender_tag;
  completion_gate *gate;
  std::optional<int> value;
  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    return channels<std::optional<int>>{};
  }
  template <class R> struct operation {
    using operation_state_concept = ex::operation_state_tag;
    completion_gate *gate;
    std::optional<int> value;
    R receiver;
    operation(completion_gate *g, std::optional<int> v, R r)
        : gate(g), value(v), receiver(std::move(r)) {}
    operation(operation &&) = delete;
    void start() & noexcept {
      gate->add(this, [](void *p, bool error) noexcept {
        auto *op = static_cast<operation *>(p);
        if (error)
          ex::set_error(std::move(op->receiver), std::exception_ptr{});
        else if (ex::get_stop_token(ex::get_env(op->receiver)).stop_requested())
          ex::set_stopped(std::move(op->receiver));
        else
          ex::set_value(std::move(op->receiver), std::move(op->value));
      });
    }
  };
  template <class R> auto connect(R r) && {
    return operation<R>{gate, value, std::move(r)};
  }
};

struct gated_process {
  using sender_concept = ex::sender_tag;
  completion_gate *gate;
  std::atomic<int> *retired;
  bool honor_stop = false;
  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    return channels<>{};
  }
  template <class R> struct operation {
    using operation_state_concept = ex::operation_state_tag;
    completion_gate *gate;
    std::atomic<int> *retired;
    bool honor_stop;
    R receiver;
    operation(completion_gate *g, std::atomic<int> *n, bool h, R r)
        : gate(g), retired(n), honor_stop(h), receiver(std::move(r)) {}
    operation(operation &&) = delete;
    ~operation() {
      if (retired)
        ++*retired;
    }
    void start() & noexcept {
      gate->add(this, [](void *p, bool error) noexcept {
        auto *op = static_cast<operation *>(p);

        const auto token = ex::get_stop_token(ex::get_env(op->receiver));
        if (error)
          ex::set_error(std::move(op->receiver), std::exception_ptr{});
        else if (op->honor_stop && token.stop_requested())
          ex::set_stopped(std::move(op->receiver));
        else
          ex::set_value(std::move(op->receiver));
      });
    }
  };
  template <class R> auto connect(R r) && {
    return operation<R>{gate, retired, honor_stop, std::move(r)};
  }
};

struct cancelled_process {
  using sender_concept = ex::sender_tag;
  std::atomic<int> *retired;
  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    return channels<>{};
  }
  template <class R> struct operation {
    using operation_state_concept = ex::operation_state_tag;
    struct callback {
      operation *owner;
      void operator()() const noexcept {
        ex::set_stopped(std::move(owner->receiver));
      }
    };
    std::atomic<int> *retired;
    R receiver;
    std::optional<ex::inplace_stop_callback<callback>> registration;
    operation(std::atomic<int> *n, R r) : retired(n), receiver(std::move(r)) {}
    operation(operation &&) = delete;
    ~operation() {
      registration.reset();
      ++*retired;
    }
    void start() & noexcept {
      registration.emplace(ex::get_stop_token(ex::get_env(receiver)),
                           callback{this});
    }
  };
  template <class R> auto connect(R r) && {
    return operation<R>{retired, std::move(r)};
  }
};

struct observation {
  std::mutex mutex;

  int terminals{};
  enum class kind { pending, value, error, stopped } outcome = kind::pending;
  ex::consumption_report report{};
  std::optional<ex::consumption_error<std::exception_ptr>> failure;
  std::atomic<int> *retired{};
  int retired_at_terminal{};
  void (*destroy_owner)(void *) noexcept {};
  void *owner{};
};

inline auto root_environment(std::stop_token token) noexcept {
  return ex::prop{ex::get_stop_token, token};
}

struct sink {
  using receiver_concept = ex::receiver_tag;
  observation *out;
  std::stop_token token;
  auto get_env() const noexcept { return root_environment(token); }
  void finish(
      observation::kind result, ex::consumption_report report,
      std::optional<ex::consumption_error<std::exception_ptr>> error) noexcept {
    // Snapshot everything before optional terminal-entry owner destruction.
    auto *target = out;
    auto destroy = target->destroy_owner;
    auto owner = target->owner;
    {
      std::lock_guard lock(target->mutex);
      ++target->terminals;
      target->outcome = result;
      target->report = report;

      target->failure = std::move(error);
      if (target->retired)
        target->retired_at_terminal = target->retired->load();
    }

    if (destroy)
      destroy(owner);
  }
  void set_value(ex::consumption_report report) && noexcept {
    finish(observation::kind::value, report, {});
  }
  void set_error(ex::consumption_error<std::exception_ptr> error) && noexcept {
    finish(observation::kind::error, {}, std::move(error));
  }
  void set_stopped() && noexcept { finish(observation::kind::stopped, {}, {}); }
};
} // namespace test_support
