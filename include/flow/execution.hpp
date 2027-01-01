#pragma once

#include <flow/detail/execution/algorithms.hpp>
#include <flow/detail/execution/awaitable.hpp>
#include <flow/detail/execution/bulk.hpp>
#include <flow/detail/execution/fan-in.hpp>
#include <flow/detail/execution/if-then-else.hpp>
#include <flow/detail/execution/let.hpp>
#include <flow/detail/execution/loop.hpp>
#include <flow/detail/execution/native-poll.hpp>
#include <flow/detail/execution/parallel-scheduler.hpp>
#include <flow/detail/execution/scope.hpp>
#include <flow/detail/execution/select.hpp>
#include <flow/detail/execution/spawn.hpp>
#include <flow/detail/execution/task-scheduler.hpp>
#include <flow/detail/execution/task.hpp>
#include <flow/detail/execution/transitions.hpp>
#include <flow/detail/execution/variants.hpp>
#include <flow/detail/execution/wait.hpp>

#include <execution>

namespace flow::execution {

using std::execution::par;
using std::execution::par_unseq;
using std::execution::parallel_policy;
using std::execution::parallel_unsequenced_policy;
using std::execution::seq;
using std::execution::sequenced_policy;
using std::execution::unseq;
using std::execution::unsequenced_policy;

} // namespace flow::execution
