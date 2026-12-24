#include <flow/execution.hpp>

#include <tuple>

extern "C" int deployment_check() {
  namespace ex = ::flow::execution;

  auto result = ex::sync_wait(
      ex::just(21) | ex::then([](int value) noexcept { return value * 2; }));

  return result && std::get<0>(*result) == 42;
}
