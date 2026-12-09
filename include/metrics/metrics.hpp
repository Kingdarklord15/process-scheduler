#pragma once

#include <vector>

#include "metrics/simulation_result.hpp"

namespace sched {

/// Computes the summary from per-process and per-core results.
///
/// Definitions (see docs/architecture.md §10):
///  - turnaround = completion - arrival
///  - waiting    = turnaround - total CPU - total I/O (includes the context
///                 switch that loads the process; a process is READY while
///                 being switched in)
///  - response   = first moment on the CPU - arrival (after the switch)
///  - CPU utilization = busy / (cores * makespan); switching is overhead,
///    not busy time
///  - throughput = completed processes / makespan
///  - fairness   = Jain's index of slowdown (turnaround / (CPU + I/O))
[[nodiscard]] Summary summarize(const std::vector<ProcessResult>& processes,
                                const std::vector<CoreResult>& cores, SimTime makespan);

/// Jain's fairness index: (sum x)^2 / (n * sum x^2); 1.0 when all equal.
[[nodiscard]] double jainIndex(const std::vector<double>& values);

}  // namespace sched
