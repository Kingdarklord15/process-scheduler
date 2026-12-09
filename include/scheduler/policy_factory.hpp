#pragma once

#include <memory>
#include <string>
#include <vector>

#include "scheduler/scheduler.hpp"

namespace sched {

/// Build a policy from a short text spec (used by the CLI and benchmarks):
///
///   fcfs                      sjf                     srtf
///   rr[:Q]                    (default Q = 4)
///   priority[:aging=N]        non-preemptive, lower number = more important
///   priority-p[:aging=N]      preemptive
///   mlfq[:Q1/Q2/...][:boost=N][:aging=N]   bottom level FCFS
///   mlq                       system: RR(2) > interactive: RR(8) > batch: FCFS
///   percore:<cores>:<inner>[:steal][:balance=N]   e.g. percore:4:rr:8:steal
///
/// Throws InvalidOperation for unknown or malformed specs.
[[nodiscard]] std::unique_ptr<IScheduler> makePolicy(const std::string& spec);

/// The policies compared by `scheduler compare` and the benchmarks.
[[nodiscard]] std::vector<std::string> standardPolicySpecs();

}  // namespace sched
