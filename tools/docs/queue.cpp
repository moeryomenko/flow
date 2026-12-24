#include <flow/ext/queue.hpp>

int main() try {
  using flow::queue_status;

  flow::bounded_queue<int> queue(2);
  const auto first = queue.try_push(10);
  const auto second = queue.try_push(20);
  const auto third = queue.try_push(30);
  queue.close();

  if (first != queue_status::success || second != queue_status::success ||
      third != queue_status::full)
    return 1;

  if (queue.try_push(40) != queue_status::closed)
    return 2;

  auto a = queue.try_pop();

  auto b = queue.try_pop();
  if (!a || !b || *a != 10 || *b != 20)
    return 3;

  auto end = queue.try_pop();

  return !end && end.error() == queue_status::closed ? 0 : 4;
} catch (...) {
  return 5;
}
