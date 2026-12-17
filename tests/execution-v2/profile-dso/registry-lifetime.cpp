#include <cstdio>
#include <dlfcn.h>

namespace {
int check(const char *path, int profile, int expected) {
  void *handle = dlopen(path, RTLD_NOW | RTLD_LOCAL);
  if (!handle) {
    std::fprintf(stderr, "%s\n", dlerror());
    return 1;
  }
  using Register = int (*)(int) noexcept;

  const auto reg = reinterpret_cast<Register>(
      dlsym(handle, "sched_flow_execution_register_profile"));
  const bool match = reg && reg(profile) == expected;

  const int closed = dlclose(handle);

  return match && closed == 0 ? 0 : 2;
}
} // namespace

int main(int argc, char **argv) {
  if (argc != 2)
    return 1;
  // No link dependency on the registry in this executable.
  if (check(argv[1], 1, 0) || check(argv[1], 2, 1) || check(argv[1], 1, 0))
    return 2;

  return 0;
}
