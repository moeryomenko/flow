#pragma once

#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>

inline std::FILE *temporary_file() {
  char path[] = "./flow-test-XXXXXX";

  const int fd = ::mkstemp(path);
  if (fd < 0)
    return nullptr;

  if (::unlink(path) != 0) {
    const int error = errno;
    static_cast<void>(::close(fd));
    errno = error;
    return nullptr;
  }

  std::FILE *stream = ::fdopen(fd, "w+");
  if (!stream) {
    const int error = errno;
    static_cast<void>(::close(fd));
    errno = error;
  }
  return stream;
}
