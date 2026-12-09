#pragma once

#include <map>
#include <string>
#include <vector>

#include "resources/resource_types.hpp"

namespace sched {

/// Result of the Banker's safety algorithm.
struct SafetyResult {
    bool safe = false;
    std::vector<Pid> sequence;  ///< a safe completion order (all PIDs if safe)
    std::vector<Pid> stuck;     ///< processes that can never finish (if unsafe)
};

/// Banker's safety check: can every process finish, in some order, if each
/// may still request up to (maximum - allocation)? Ties pick the lowest PID,
/// so the sequence is deterministic.
[[nodiscard]] SafetyResult bankersSafety(const ResourceVector& available,
                                         const std::map<Pid, ResourceVector>& maximum,
                                         const std::map<Pid, ResourceVector>& allocation);

/// Would granting `request` to `pid` leave the system in a safe state?
/// (Assumes the request is within the claim and currently available.)
[[nodiscard]] bool bankersRequestIsSafe(const ResourceState& state, Pid pid, const ResourceVector& request);

/// Result of deadlock detection.
struct DetectionResult {
    bool deadlocked = false;
    std::vector<Pid> processes;            ///< all deadlocked processes, ascending
    std::vector<std::vector<Pid>> cycles;  ///< circular waits found in the wait-for graph
};

/// Multi-instance detection (matrix algorithm): processes that cannot finish
/// even if every other process releases everything it holds.
[[nodiscard]] DetectionResult detectDeadlock(const ResourceState& state);

/// Wait-for graph: p -> q when p waits for a resource type q holds.
[[nodiscard]] std::map<Pid, std::vector<Pid>> waitForGraph(const ResourceState& state);

/// Elementary cycles of a directed graph, one per strongly connected
/// component that contains a cycle (enough to show each circular wait).
[[nodiscard]] std::vector<std::vector<Pid>> findCycles(const std::map<Pid, std::vector<Pid>>& graph);

/// Text and Graphviz renderings of the resource-allocation graph.
[[nodiscard]] std::string renderResourceState(const ResourceState& state);
[[nodiscard]] std::string resourceGraphDot(const ResourceState& state);

}  // namespace sched
