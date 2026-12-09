#pragma once

#include <string>
#include <vector>

#include "events/simulation_engine.hpp"
#include "metrics/simulation_result.hpp"
#include "style.hpp"

namespace sched::cli {

/// A box-drawn table. Cells may contain color codes; widths are measured on
/// the visible text.
class Table {
public:
    explicit Table(std::vector<std::string> headers, std::vector<bool> rightAlign = {});
    void add(std::vector<std::string> row);
    [[nodiscard]] std::string render(const Style& st) const;

private:
    std::vector<std::string> headers_;
    std::vector<bool> right_;
    std::vector<std::vector<std::string>> rows_;
};

[[nodiscard]] std::string section(const Style& st, const std::string& title);
[[nodiscard]] std::string ok(const Style& st, const std::string& msg);
[[nodiscard]] std::string meter(const Style& st, double pct, int width = 20);

/// Colored Gantt chart: one row per core, a block per run slice labelled
/// with the process name, hatched context switches, dotted idle time, a
/// time axis and a color legend.
[[nodiscard]] std::string prettyGantt(const SimulationResult& r, const Style& st);
[[nodiscard]] std::string prettyResults(const SimulationResult& r, const Style& st);
[[nodiscard]] std::string prettySummary(const SimulationResult& r, const Style& st);
[[nodiscard]] std::string prettyLog(const SimulationResult& r, const Style& st, std::size_t maxLines);
/// Comparison table with the best value of each column in green and the
/// worst in red.
[[nodiscard]] std::string prettyComparison(const std::vector<SimulationResult>& runs, const Style& st);
[[nodiscard]] std::string prettyTrace(const InstantSnapshot& snap, const std::vector<std::string>& names,
                                      const Style& st);

}  // namespace sched::cli
