#include <boost/ut.hpp>

#include <cerrno>
#include <csignal>
#include <string>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

int main(int argc, char **argv) {
  using namespace boost::ut;
  if (argc < 2)
    return 2;
  "profile mismatch aborts with the expected diagnostic"_test = [&] {
    int descriptors[2];
    if (pipe(descriptors) != 0) {
      expect(false) << "pipe failed";
      return;
    }

    const auto pid = fork();

    if (pid == 0) {
      close(descriptors[0]);
      if (dup2(descriptors[1], STDERR_FILENO) < 0)
        _exit(127);
      close(descriptors[1]);
      const rlimit no_core{0, 0};
      if (setrlimit(RLIMIT_CORE, &no_core) != 0)
        _exit(127);
      execv(argv[1], argv + 1);
      _exit(127);
    }
    close(descriptors[1]);
    if (pid < 0) {
      close(descriptors[0]);
      expect(false) << "fork failed";
      return;
    }

    std::string diagnostic;
    char buffer[4096];

    for (;;) {
      const auto count = read(descriptors[0], buffer, sizeof(buffer));

      if (count > 0) {
        diagnostic.append(buffer, static_cast<std::size_t>(count));
      } else if (count < 0 && errno == EINTR) {
        continue;
      } else {
        expect(count == 0);
        break;
      }
    }
    close(descriptors[0]);
    int status = 0;
    pid_t waited;
    do {
      waited = waitpid(pid, &status, 0);
    } while (waited < 0 && errno == EINTR);
    expect(waited == pid);
    expect(WIFSIGNALED(status));
    expect(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT);
    const std::string expected = std::string(argc > 2 ? "first-loaded\n" : "") +
                                 "Flow execution profiles are incompatible\n";
    expect(diagnostic == expected);
  };

  return cfg<override>.run();
}
