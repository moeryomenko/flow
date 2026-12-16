#pragma once

#include <sched-flow/detail/execution/algorithms.hpp>
#include <sched-flow/detail/execution/awaitable.hpp>
#include <sched-flow/detail/execution/bulk.hpp>
#include <sched-flow/detail/execution/fan-in.hpp>
#include <sched-flow/detail/execution/let.hpp>
#include <sched-flow/detail/execution/loop.hpp>
#include <sched-flow/detail/execution/native-poll.hpp>
#include <sched-flow/detail/execution/parallel-scheduler.hpp>
#include <sched-flow/detail/execution/scope.hpp>
#include <sched-flow/detail/execution/spawn.hpp>
#include <sched-flow/detail/execution/task-scheduler.hpp>
#include <sched-flow/detail/execution/task.hpp>
#include <sched-flow/detail/execution/transitions.hpp>
#include <sched-flow/detail/execution/variants.hpp>
#include <sched-flow/detail/execution/wait.hpp>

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
