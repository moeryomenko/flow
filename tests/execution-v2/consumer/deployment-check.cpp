#include <boost/ut.hpp>

#include <cerrno>
#include <dlfcn.h>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;

struct process_result {
  int status;
  std::string output;
};

process_result run(const std::vector<std::string> &command) {
  int pipe_fds[2];
  if (pipe(pipe_fds) != 0)
    throw std::runtime_error("pipe failed");
  const auto pid = fork();

  if (pid == 0) {
    close(pipe_fds[0]);
    if (dup2(pipe_fds[1], STDOUT_FILENO) < 0 ||
        dup2(pipe_fds[1], STDERR_FILENO) < 0)
      _exit(127);
    close(pipe_fds[1]);
    std::vector<char *> args;

    for (const auto &arg : command)
      args.push_back(const_cast<char *>(arg.c_str()));
    args.push_back(nullptr);
    execv(args.front(), args.data());
    _exit(127);
  }
  close(pipe_fds[1]);
  if (pid < 0) {
    close(pipe_fds[0]);
    throw std::runtime_error("fork failed");
  }

  std::string output;
  char buffer[4096];

  for (;;) {
    const auto count = read(pipe_fds[0], buffer, sizeof(buffer));

    if (count > 0)
      output.append(buffer, static_cast<std::size_t>(count));
    else if (count < 0 && errno == EINTR)
      continue;
    else if (count == 0)
      break;
    else
      throw std::runtime_error("read failed");
  }
  close(pipe_fds[0]);
  int status = 0;

  while (waitpid(pid, &status, 0) == -1)
    if (errno != EINTR)
      throw std::runtime_error("waitpid failed");
  return {status, output};
}

std::string read(const fs::path &path) {
  std::ifstream input(path);
  if (!input)
    throw std::runtime_error("cannot read " + path.string());
  return {std::istreambuf_iterator<char>(input), {}};
}

int main(int argc, char **argv) {
  using namespace boost::ut;
  if (argc != 8)
    return 2;
  const std::string reader = argv[1], libdir = argv[3], soname = argv[5];
  const fs::path installed = fs::canonical(fs::path(argv[2]) / libdir);
  const fs::path registry = fs::canonical(argv[4]);
  const fs::path scratch =
      fs::current_path() / ("deployment-" + std::to_string(getpid()));
  struct cleanup {
    fs::path path;
    ~cleanup() {
      std::error_code error;
      fs::remove_all(path, error);
    }
  } guard{scratch};
  if (!fs::create_directory(scratch))
    throw std::runtime_error("deployment scratch already exists");
  const auto stage = scratch / "stage";
  fs::create_directories(stage / "bin");
  fs::create_directories(stage / libdir / "plugins");
  fs::copy_file(argv[6], stage / "bin/app");
  fs::copy_file(argv[7], stage / libdir / "plugins/test.so");
  fs::copy_file(registry, stage / libdir / soname);
  const auto bundle = scratch / "moved bundle";
  fs::rename(stage, bundle);
  const auto app = bundle / "bin/app";
  const auto plugin = bundle / libdir / "plugins/test.so";
  const auto library = bundle / libdir / soname;
  const auto tags = [&](const fs::path &image) {
    const auto result = run({reader, "-d", image.string()});

    if (!WIFEXITED(result.status) || WEXITSTATUS(result.status) != 0)
      throw std::runtime_error("readelf failed: " + result.output);
    return result.output;
  };

  "installed registry has the expected identity"_test = [&] {
    expect(registry.parent_path() == installed);
    expect(fs::equivalent(installed / soname, registry));

    const auto text = tags(registry);

    expect(text.find("SONAME") != std::string::npos);
    expect(text.find("[" + soname + "]") != std::string::npos);
    expect(text.find("NODELETE") != std::string::npos);

    const auto symbols = run({reader, "--dyn-syms", "-W", registry.string()});
    expect(WIFEXITED(symbols.status) && WEXITSTATUS(symbols.status) == 0);
    const std::string registration = "flow_execution_register_profile";
    expect(symbols.output.find(" " + registration + "\n") != std::string::npos);
    expect(symbols.output.find("sched_" + registration) == std::string::npos);
  };

  "relocated executable and plugin have expected dynamic tags"_test = [&] {
    for (const auto &[image, origin] :
         std::vector<std::pair<fs::path, std::string>>{
             {app, "$ORIGIN/../" + libdir}, {plugin, "$ORIGIN/.."}}) {
      const auto text = tags(image);

      expect(text.find("NODELETE") == std::string::npos);

      for (const auto &[key, value] :
           std::vector<std::pair<std::string, std::string>>{
               {"NEEDED", soname}, {"RUNPATH", origin}}) {
        bool found = false;
        std::size_t start = 0;

        while (start < text.size()) {
          const auto end = text.find('\n', start);
          const auto line = text.substr(start, end - start);
          found |= line.find(key) != std::string::npos &&
                   line.find("[" + value + "]") != std::string::npos;
          if (end == std::string::npos)
            break;
          start = end + 1;
        }
        expect(found);
      }
    }
  };

  "loader rejects a missing registry then loads the restored bundle"_test =
      [&] {
        const auto initial = run({app.string()});

        expect(WIFEXITED(initial.status) && WEXITSTATUS(initial.status) == 0);

        auto missing = library;
        missing.replace_extension(".missing");
        fs::rename(library, missing);
        const auto failure = run({app.string()});

        expect(!WIFEXITED(failure.status) || WEXITSTATUS(failure.status) != 0);
        expect(failure.output.find(soname) != std::string::npos);
        void *handle = dlopen(plugin.c_str(), RTLD_NOW | RTLD_LOCAL);
        expect(handle == nullptr);
        const char *error = dlerror();
        expect(error && std::string(error).find(soname) != std::string::npos);
        if (handle)
          dlclose(handle);
        fs::rename(missing, library);
        const auto success = run({app.string()});

        expect(WIFEXITED(success.status) && WEXITSTATUS(success.status) == 0);
        handle = dlopen(plugin.c_str(), RTLD_NOW | RTLD_LOCAL);
        expect(handle != nullptr);
        if (handle) {
          const auto entry =
              reinterpret_cast<int (*)()>(dlsym(handle, "deployment_check"));
          expect(entry != nullptr);
          if (entry)
            expect(entry() == 1);
          expect(
              read("/proc/self/maps").find(fs::canonical(library).string()) !=
              std::string::npos);
          expect(dlclose(handle) == 0);
          void *retained = dlopen(plugin.c_str(), RTLD_NOW | RTLD_NOLOAD);
          expect(retained == nullptr);
          if (retained)
            dlclose(retained);
        }
      };
  return cfg<override>.run();
}
