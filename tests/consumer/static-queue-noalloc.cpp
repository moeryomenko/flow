#include <cstdlib>
#include <new>
#include <string_view>

namespace erased_test {
extern bool fail_ordinary_allocation;
}

void run_static_queue_checks();

int main(int argc, char **argv) {
  // The driver and erased-allocation.cpp are never linked into the TSan test.
  erased_test::fail_ordinary_allocation = true;
  if (argc == 2 && std::string_view(argv[1]) == "--probe-new") {
    // Explicit, indirect call: do not let an elided new-expression pass the
    // probe.
    using allocate_fn = void *(*)(std::size_t);

    allocate_fn volatile allocate = static_cast<allocate_fn>(&::operator new);
    void *p = allocate(64);
    ::operator delete(p);
    return EXIT_FAILURE;
  }
  if (argc != 1)
    return EXIT_FAILURE;

  run_static_queue_checks();
}
