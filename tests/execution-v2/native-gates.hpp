#pragma once

#include <semaphore>

namespace execution_test {

struct cpu_publications {
  void *fabric = nullptr;
  unsigned attempts = 0;
};

void watch_cpu_publications(cpu_publications *) noexcept;
void watch_io_publications(unsigned *) noexcept;
void watch_accepted_io_publication(std::binary_semaphore *) noexcept;

class cpu_gate {
public:
  explicit cpu_gate(void *fabric);
  cpu_gate(const cpu_gate &) = delete;
  ~cpu_gate();

private:
  void *fabric_;
};

class io_gate {
public:
  explicit io_gate(void *runtime) noexcept;
  io_gate(const io_gate &) = delete;
  ~io_gate();

private:
  void *runtime_;
};

} // namespace execution_test
