#pragma once

#include <string>
#include <vector>

#include "metrics/simulation_result.hpp"

namespace sched {

/// Text renderers used by the CLI and examples.
[[nodiscard]] std::string renderProcessTable(const SimulationResult& r);
[[nodiscard]] std::string renderSummary(const SimulationResult& r);
/// One line per core: "|  P1  |cs|  P2  |" with time marks underneath.
[[nodiscard]] std::string renderGantt(const SimulationResult& r);
/// Compact slice list: "Core 0: [0-5 P1] [5-6 cs>P2] [6-9 P2]".
[[nodiscard]] std::string renderGanttList(const SimulationResult& r);
[[nodiscard]] std::string renderLog(const SimulationResult& r, std::size_t maxLines = 200);
/// Side-by-side comparison of several runs on the same workload.
[[nodiscard]] std::string renderComparison(const std::vector<SimulationResult>& runs);

/// CSV exports (header + rows).
[[nodiscard]] std::string processesCsv(const SimulationResult& r);
[[nodiscard]] std::string ganttCsv(const SimulationResult& r);
[[nodiscard]] std::string comparisonCsv(const std::vector<SimulationResult>& runs);

/// Whole result as JSON (summary, processes, cores, gantt, deadlocks) for
/// external tools such as a web dashboard.
[[nodiscard]] std::string resultJson(const SimulationResult& r);

}  // namespace sched
