#include <chrono>
#include <csignal>
#include <iostream>
#include <string>
#include <string_view>
#include <thread>
#include <unistd.h>

int main(int argc, char **argv) {
  if (argc > 1 && std::string_view{argv[1]} == "signal") {
    std::raise(SIGTERM);

    return 2;
  }

  if (argc > 1 && std::string_view{argv[1]} == "wait") {
    for (;;)
      pause();
  }
  if (argc > 3 && std::string_view{argv[3]} == "errors") {
    std::cerr << std::string(65536, 'e');

    return 0;
  }
  if (argc > 3 && std::string_view{argv[3]} == "emit") {
    std::string const block(8192, 'x');
    for (int i = 0; i < 16; ++i) {
      std::cout.write(block.data(), static_cast<std::streamsize>(block.size()));
      std::cerr.write(block.data(), static_cast<std::streamsize>(block.size()));
    }

    return 0;
  }

  std::this_thread::sleep_for(std::chrono::seconds{3});
}
