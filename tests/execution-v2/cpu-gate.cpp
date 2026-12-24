#include "native-gates.hpp"

#include "fabric.hpp"

namespace flow::cpu::workers {

struct fabric_test_access {
  static void lock(fabric &owner) {
    std::lock(owner.mutex_, owner.ingress_mutex_);
  }
  static void unlock(fabric &owner) noexcept {
    owner.ingress_mutex_.unlock();
    owner.mutex_.unlock();
  }
};

} // namespace flow::cpu::workers

namespace {

namespace workers = flow::cpu::workers;
thread_local execution_test::cpu_publications *observed = nullptr;

} // namespace

extern "C" workers::publication
__real__ZN4flow3cpu7workers6fabric7publishERKNS1_4workEb(workers::fabric *,
                                                         const workers::work &,
                                                         bool) noexcept;

extern "C" workers::publication
__wrap__ZN4flow3cpu7workers6fabric7publishERKNS1_4workEb(
    workers::fabric *fabric, const workers::work &item,
    bool realtime) noexcept {
  if (observed != nullptr) {
    observed->fabric = fabric;
    ++observed->attempts;
  }

  return __real__ZN4flow3cpu7workers6fabric7publishERKNS1_4workEb(fabric, item,
                                                                  realtime);
}

namespace execution_test {

void watch_cpu_publications(cpu_publications *probe) noexcept {
  observed = probe;
}

cpu_gate::cpu_gate(void *fabric) : fabric_(fabric) {
  workers::fabric_test_access::lock(*static_cast<workers::fabric *>(fabric_));
}

cpu_gate::~cpu_gate() {
  workers::fabric_test_access::unlock(*static_cast<workers::fabric *>(fabric_));
}

} // namespace execution_test
