#pragma once

#include <utility>

namespace sched_flow::native_detail::detail {

struct hosted_work {
  void (*execute)(hosted_work &) noexcept;
  hosted_work *next = nullptr;
};

class hosted_queue {
public:
  [[nodiscard]] bool empty() const noexcept { return head_ == nullptr; }

  void push(hosted_work &item) noexcept {
    *tail_ = &item;
    tail_ = &item.next;
  }

  hosted_work *pop() noexcept {
    auto *item = head_;
    if (item != nullptr) {
      head_ = std::exchange(item->next, nullptr);
      if (head_ == nullptr) {
        tail_ = &head_;
      }
    }

    return item;
  }

private:
  hosted_work *head_ = nullptr;
  hosted_work **tail_ = &head_;
};

} // namespace sched_flow::native_detail::detail
