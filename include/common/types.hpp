#pragma once

#include <cstdint>

namespace sched {

/// Simulation time in integer ticks. Integers keep every run exactly
/// repeatable: no floating-point rounding can change an ordering.
using SimTime = std::int64_t;

/// Process identifier. Assigned from 1 upward and never reused within a run.
using Pid = std::int32_t;

/// Simulated CPU core identifier (0-based).
using CoreId = std::int32_t;

/// Scheduling priority. Whether a lower or a higher number means "more
/// important" is a scheduling-policy setting, not a property of the value.
using Priority = std::int32_t;

/// Identifier of a simulated resource type (Phase 8).
using ResourceId = std::int32_t;

/// Memory amounts in simulated kilobytes.
using MemoryKb = std::int64_t;

}  // namespace sched
