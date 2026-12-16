#include <sched-flow/runtime.hpp>
#include <sched-flow/detail/native-wait.hpp>

#include <array>
#include <cerrno>
#include <cstdlib>
#include <memory>
#include <sched.h>
#include <tuple>
#include <utility>

namespace sf = sched_flow;
namespace ex = sf::native_detail;
namespace fl = sf::flow;

struct recover {
  bool accepted;
  bool operator()(fl::flow_error e) const noexcept {
    return !accepted && e == fl::flow_error::invalid_description;
  }
  bool operator()(sf::runtime_flow_failure failure) const noexcept {
    return accepted && failure.kind == sf::runtime_flow_failure_kind::failed &&
           failure.report.nodes().front().outcome == fl::outcome::failed;
  }
};

bool run(sf::runtime &rt) {
  // These tasks need no files or buffer bindings. All records outlive the wait.
  const std::array nodes{fl::node{{fl::domain::control, 0, 0}, {}}};

  fl::outcome outcome = fl::outcome::success;
  const std::array<sf::runtime_stage, 1> stages{sf::runtime_task_stage{
      &outcome, [](void *p, fl::node_id, fl::stage const &) noexcept {
        return *static_cast<fl::outcome *>(p);
      }}};
  const sf::runtime_flow_submission_view view{{nodes, {}, {}, {}}, stages};

  auto wait = sf::wait_detail::sync_wait;
#ifdef __cpp_exceptions
  fl::flow_handle first;
  auto chain = rt.submit_flow(view) |
               ex::let_value([&](sf::runtime_flow_report &report) {
                 first = report.identity;
                 return rt.submit_flow(view);
               }) |
               ex::then([&](sf::runtime_flow_report report) {
                 return report.identity != first;
               });

  auto success = wait(std::move(chain));
  if (!success || !std::get<0>(*success))
    return false;
#endif
  // Exercise both error channels. Normalize to one value type before waiting,
  // including in the exception-disabled build.
  auto expect_error = [&](sf::runtime_flow_submission_view request) {
    auto result =
        wait(rt.submit_flow(request) |
             ex::then([](sf::runtime_flow_report) noexcept { return false; }) |
             ex::upon_error(recover{!request.stages.empty()}));

    return result && std::get<0>(*result);
  };

  outcome = fl::outcome::failed;

  auto invalid = view;

  invalid.stages = {};

  return expect_error(view) && expect_error(invalid);
}

int start_and_run(sf::memory::root_account &root,
                  sf::memory::reclamation_domain &reclamation) {
  sf::runtime_control control;
  sf::runtime_config config{
      .agent_mode = sf::runtime_agent_mode::runtime_owned,
      .cpu = ::sched_getcpu(),
      .authorized_threads = 3,
      .storage = {.account = &root, .reclamation = &reclamation},
      .control = &control};

  auto layout = sf::runtime_requirements(config);
  if (!layout)
    return 1;

  void *data{};
  if (::posix_memalign(&data, layout->alignment, layout->bytes))
    return 1;

  std::unique_ptr<void, decltype(&std::free)> backing{data, &std::free};
  config.backing = {static_cast<std::byte *>(data), layout->bytes};

  auto owner = sf::make_runtime(config);
  if (!owner) {
    auto e = owner.error();
    return e.field == sf::runtime_field::native_io &&
                   (e.cause == sf::initialization_failure::unsupported ||
                    e.native_status == EPERM || e.native_status == EACCES ||
                    e.native_status == ENOSYS || e.native_status == EOPNOTSUPP)
               ? 77
               : 1;
  }
  bool ok = false;
#ifdef __cpp_exceptions
  try {
    ok = run(**owner);
  } catch (...) {
    // Still drain and join before releasing the runtime backing.
  }
#else
  ok = run(**owner);
#endif
  (*owner)->request_shutdown(sf::shutdown_mode::drain);
  auto joined = (*owner)->join();
  owner = std::unexpected(sf::initialization_error{});

  return joined == sf::runtime_join::joined && ok ? 0 : 1;
}

int main() {
  sf::memory::root_account root;

  sf::memory::reclamation_domain reclamation;
  if (!root.configure(64, 64, 1) || !reclamation.start({0, 1}))
    return 1;

  const int status = start_and_run(root, reclamation);

  return reclamation.finish() ? status : 1;
}
