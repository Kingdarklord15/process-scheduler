#pragma once

#include <string>
#include <vector>

#include "metrics/simulation_result.hpp"

namespace sched {

/// A self-contained HTML report (no external files or network): metric
/// cards, an interactive SVG Gantt chart, a sortable process table, the
/// event log, deadlocks and, if `comparison` is not empty, a chart comparing
/// other policies on the same workload. Opens in any browser.
[[nodiscard]] std::string htmlReport(const SimulationResult& run, const std::vector<SimulationResult>& comparison = {},
                                     const std::string& title = "Scheduling report");

}  // namespace sched
