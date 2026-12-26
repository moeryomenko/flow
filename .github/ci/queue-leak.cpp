#include <cstdio>
#include <cstdlib>

// A separate process checks that leak detection actually runs in this sandbox.
int main() {
  void *p = std::malloc(123);
  if (!p)
    return 1;
  std::fprintf(stderr, "intentional allocation %p\n", p);
  return 0;
}
