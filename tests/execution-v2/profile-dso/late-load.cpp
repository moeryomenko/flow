#include <cstdio>
#include <cstring>
#include <dlfcn.h>

int main(int argc, char **argv) {
  if (argc != 4)
    return 1;
  auto load = [](const char *path, const char *symbol) -> void * {
    void *handle = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!handle) {
      std::fprintf(stderr, "%s\n", dlerror());
      return nullptr;
    }
    const auto entry = reinterpret_cast<int (*)()>(dlsym(handle, symbol));
    if (!entry || entry() != 1) {
      dlclose(handle);
      return nullptr;
    }

    return handle;
  };
  void *first = load(argv[2], "profile_portable");
  if (!first)
    return 2;
  if (std::strcmp(argv[1], "reload") == 0) {
    if (dlclose(first) != 0)
      return 3;

    first = nullptr;
  } else if (std::strcmp(argv[1], "live") != 0) {
    return 4;
  }
  std::fputs("first-loaded\n", stderr);
  std::fflush(stderr);
  void *second = load(argv[3], "profile_compat");
  if (!second)
    return 5;

  const int second_closed = dlclose(second);

  const int first_closed = first ? dlclose(first) : 0;

  return second_closed || first_closed ? 6 : 0;
}
