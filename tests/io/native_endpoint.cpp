#include "native_endpoint.hpp"

#include <flow/net.hpp>

#include <boost/ut.hpp>

#include <arpa/inet.h>
#include <array>
#include <cstddef>
#include <cstring>
#include <netinet/in.h>
#include <span>
#include <sys/socket.h>

namespace {
namespace net = sched_flow::net;
namespace native = sched_flow::io::linux_native;
using namespace boost::ut;

void verify_ipv4() {
  auto const endpoint = net::parse_endpoint("192.0.2.128:4951");

  expect(fatal(endpoint.has_value()));

  auto const encoded = native::encode_endpoint(*endpoint);

  expect(fatal(eq(encoded.size, sizeof(sockaddr_in))));

  sockaddr_in address{};
  std::memcpy(&address, encoded.bytes().data(), sizeof(address));
  auto const bytes = std::as_bytes(std::span{&address, 1});

  expect(eq(address.sin_family, AF_INET));
  expect(eq(address.sin_port, htons(4951)));
  expect(eq(address.sin_addr.s_addr, htonl(0xc0000280U)));
  expect(native::decode_endpoint(bytes) == *endpoint);
}

void verify_ipv6() {
  sockaddr_in6 address{};
  address.sin6_family = AF_INET6;
  address.sin6_port = htons(65535);
  address.sin6_scope_id = 0xffeeddccU;
  address.sin6_addr.s6_addr[0] = 0xfeU;
  address.sin6_addr.s6_addr[1] = 0x80U;
  address.sin6_addr.s6_addr[15] = 0x42U;
  auto const bytes = std::as_bytes(std::span{&address, 1});
  // The decoder must also accept byte storage without a native alignment
  // promise.
  alignas(sockaddr_in6) std::array<std::byte, sizeof(address) + 1> raw{};
  auto const misaligned = std::span{raw}.subspan(1);
  std::memcpy(misaligned.data(), bytes.data(), bytes.size());
  auto const decoded = native::decode_endpoint(misaligned);

  auto const expected = net::parse_endpoint("[fe80::42%4293844428]:65535");

  expect(fatal(decoded.has_value()));
  expect(fatal(expected.has_value()));
  expect(*decoded == *expected);

  auto const encoded = native::encode_endpoint(*decoded);

  sockaddr_in6 round_trip{};

  expect(fatal(eq(encoded.size, sizeof(round_trip))));

  std::memcpy(&round_trip, encoded.bytes().data(), sizeof(round_trip));

  expect(eq(round_trip.sin6_family, address.sin6_family));
  expect(eq(round_trip.sin6_port, address.sin6_port));
  expect(eq(round_trip.sin6_scope_id, address.sin6_scope_id));
  expect(eq(round_trip.sin6_flowinfo, 0U));
  expect(eq(std::memcmp(&round_trip.sin6_addr, &address.sin6_addr,
                        sizeof(address.sin6_addr)),
            0));
}

void reject_malformed() {
  sockaddr_in6 address{};
  address.sin6_family = AF_INET6;
  auto const bytes = std::as_bytes(std::span{&address, 1});

  for (std::size_t length = 0; length < bytes.size(); ++length) {
    expect(native::decode_endpoint(bytes.first(length)) ==
           std::unexpected(native::native_endpoint_error::invalid_length))
        << length;
  }
  address.sin6_family = AF_INET;
  expect(native::decode_endpoint(bytes) ==
         std::unexpected(native::native_endpoint_error::invalid_length));
  address.sin6_family = AF_UNIX;
  expect(native::decode_endpoint(bytes) ==
         std::unexpected(native::native_endpoint_error::unsupported_family));
  address.sin6_family = AF_INET6;
  address.sin6_flowinfo = htonl(1);
  expect(native::decode_endpoint(bytes) ==
         std::unexpected(native::native_endpoint_error::unsupported_flow_info));

  sockaddr_storage storage{};
  std::memcpy(&storage, &address, sizeof(address));

  expect(native::decode_endpoint(std::as_bytes(std::span{&storage, 1})) ==
         std::unexpected(native::native_endpoint_error::invalid_length));
}
} // namespace

int main() {
  "IPv4 uses the native family and network byte order"_test = &verify_ipv4;

  "IPv6 round-trips unaligned storage and the full scope ID"_test =
      &verify_ipv6;
  "malformed lengths, families and flow information are rejected"_test =
      &reject_malformed;
  return cfg<override>.run();
}
