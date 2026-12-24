#include "io-cases.hpp"

#include <stdexcept>
#include <string>
#include <system_error>

#ifdef FLOW_BENCH_HAS_LINUX_URING
#include <flow/linux_uring/net.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <memory>
#include <netinet/in.h>
#include <optional>
#include <span>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#include <variant>

namespace flow::bench::cli {
namespace {
namespace ex = sched_flow::native_detail;
namespace io = sched_flow::io;
namespace net = sched_flow::net;
using namespace std::chrono_literals;
using clock = std::chrono::steady_clock;

struct fd {
  int value{-1};
  ~fd() {
    if (value >= 0)
      ::close(value);
  }
  fd(fd const &) = delete;
  fd &operator=(fd const &) = delete;
  explicit fd(int value) : value(value) {}
  int release() { return std::exchange(value, -1); }
};

template <class T> struct receiver {
  using receiver_concept = ex::receiver_t;
  std::optional<T> *value;
  std::optional<io::io_error> *error;
  bool *done;
  auto get_env() const noexcept -> ex::empty_env { return {}; }
  void set_value(T result) && noexcept {
    value->emplace(std::move(result));
    *done = true;
  }
  void set_value() && noexcept
    requires std::same_as<T, std::monostate>
  {
    value->emplace();
    *done = true;
  }
  void set_error(io::io_error result) && noexcept {
    *error = result;
    *done = true;
  }
  void set_stopped() && noexcept { *done = true; }
};

template <class T, class Sender, class Drive>
T run(Sender sender, Drive drive) {
  std::optional<T> value;

  std::optional<io::io_error> error;

  bool done = false;
  auto state =
      ex::connect(std::move(sender), receiver<T>{&value, &error, &done});
  ex::start(state);
  const auto limit = clock::now() + 5s;
  while (!done) {
    if (clock::now() >= limit)
      std::terminate();

    drive();
  }

  if (error)
    throw std::runtime_error("Flow I/O operation failed: " +
                             error->code.message());

  if (!value)
    throw std::runtime_error("Flow I/O operation stopped");

  return std::move(*value);
}
} // namespace

std::vector<case_result> run_io_case(std::string_view id, std::uint64_t seed) {
  registry cases;

  std::array<std::byte, 4096> input{}, output{};
  for (std::size_t i = 0; i != input.size(); ++i)
    input[i] = static_cast<std::byte>((seed + i * 31) & 255U);

  if (id == file_case) {
    auto context = io::linux_uring::file_context::start_development_probe();
    if (!context)
      throw std::system_error(std::make_error_code(std::errc::not_supported),
                              "file provider unsupported: " +
                                  context.error().message());
    fd source(::memfd_create("flow-bench", MFD_CLOEXEC));

    if (source.value < 0)
      throw std::runtime_error("memfd_create failed");

    auto file = context->adopt_file(source.value);
    if (!file)
      throw std::runtime_error("adopt_file failed: " +
                               file.error().code.message());

    source.release();

    auto drive = [&] { context->wait_until(clock::now() + 5ms); };
    cases
        .micro(
            std::string(id),
            [&] {
              auto deadline = clock::now() + 2s;

              auto written = run<io::transfer_result>(
                  io::write_all_at(*file, input, 0, {.deadline = deadline}),
                  drive);

              auto read = run<io::transfer_result>(
                  io::read_exactly_at(*file, output, 0, {.deadline = deadline}),
                  drive);
              if (written.bytes != input.size() || read.bytes != input.size() ||
                  output != input)
                throw std::runtime_error("file roundtrip data mismatch");
            })
        .unit("roundtrip")
        .epochs(11)
        .warmup(1);
    auto results = cases.run();

    run<std::monostate>(io::close(*file), drive);

    return results;
  }

  if (id == tcp_case) {
    auto context = net::linux_uring_context::start_development_probe();
    if (!context)
      throw std::system_error(std::make_error_code(std::errc::not_supported),
                              "TCP provider unsupported: " +
                                  context.error().message());

    auto drive = [&] { (*context)->run_one(clock::now() + 5ms); };

    constexpr net::ipv4_address loopback{{127, 0, 0, 1}};
    auto listener =
        run<net::socket_handle>((*context)->listen({loopback, 0}, 1), drive);
    auto endpoint =
        run<net::endpoint>((*context)->local_endpoint(listener), drive);
    fd peer(::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0));

    if (peer.value < 0)
      throw std::runtime_error("TCP socket creation failed");

    const timeval timeout{2, 0};
    if (::setsockopt(peer.value, SOL_SOCKET, SO_RCVTIMEO, &timeout,
                     sizeof(timeout)) != 0)
      throw std::runtime_error("TCP receive timeout configuration failed");
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons(endpoint.port());

    if (::connect(peer.value, reinterpret_cast<sockaddr *>(&address),
                  sizeof(address)) != 0)
      throw std::runtime_error("TCP loopback connect failed");

    auto incoming = run<net::accepted_socket>(net::accept(listener), drive);
    run<std::monostate>(net::close(listener), drive);
    cases
        .micro(std::string(id),
               [&] {
                 auto sent = run<io::transfer_result>(
                     net::send_all(incoming.socket, input,
                                   {.deadline = clock::now() + 2s}),
                     drive);

                 std::size_t offset = 0;
                 while (offset != output.size()) {
                   auto count = ::recv(peer.value, output.data() + offset,
                                       output.size() - offset, 0);
                   if (count <= 0)
                     throw std::runtime_error("TCP loopback receive failed");

                   offset += static_cast<std::size_t>(count);
                 }
                 if (sent.bytes != input.size() || output != input)
                   throw std::runtime_error("TCP loopback data mismatch");
               })
        .unit("roundtrip")
        .epochs(11)
        .warmup(1);
    auto results = cases.run();

    run<std::monostate>(net::close(incoming.socket), drive);

    const auto limit = clock::now() + 5s;
    while (!(*context)->try_close()) {
      if (clock::now() >= limit)
        std::terminate();

      drive();
    }

    return results;
  }

  throw std::runtime_error("unknown I/O case: " + std::string(id));
}
} // namespace flow::bench::cli
#else
namespace flow::bench::cli {

std::vector<case_result> run_io_case(std::string_view id, std::uint64_t) {
  if (id == file_case || id == tcp_case)
    throw std::system_error(
        std::make_error_code(std::errc::not_supported),
        "I/O benchmark unsupported: Flow linux_uring provider not built");
  throw std::runtime_error("unknown I/O case: " + std::string(id));
}
} // namespace flow::bench::cli
#endif
