#pragma once

#include <map>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include "events/simulation_engine.hpp"

namespace sched::test {

inline ProcessSpec proc(std::string name, SimTime arrival, std::vector<SimTime> bursts,
                        Priority priority = 0, std::string category = "default") {
    return ProcessSpec{std::move(name), arrival, priority, BurstSequence::alternating(bursts), 0,
                       std::nullopt, std::move(category)};
}

inline ProcessResult byName(const SimulationResult& r, const std::string& name) {
    for (const auto& p : r.processes) {
        if (p.name == name) return p;
    }
    throw std::runtime_error("no process " + name);
}

/// Run slices only, per core, as (name, start, end).
struct Slice {
    std::string name;
    SimTime start;
    SimTime end;
    friend bool operator==(const Slice&, const Slice&) = default;
};

inline std::vector<Slice> runSlices(const SimulationResult& r, CoreId core = 0) {
    std::map<Pid, std::string> names;
    for (const auto& p : r.processes) names[p.pid] = p.name;
    std::vector<Slice> out;
    for (const auto& g : r.gantt) {
        if (g.core == core && g.kind == GanttSlice::Kind::Run) out.push_back({names[g.pid], g.start, g.end});
    }
    return out;
}

inline std::ostream& operator<<(std::ostream& os, const Slice& s) {
    return os << '{' << s.name << ' ' << s.start << '-' << s.end << '}';
}

}  // namespace sched::test

namespace sched {
inline void PrintTo(const GanttSlice& g, std::ostream* os) {
    *os << '{' << (g.kind == GanttSlice::Kind::Run ? "run" : "cs") << " c" << g.core << " P" << g.pid << ' '
        << g.start << '-' << g.end << '}';
}
}  // namespace sched

namespace sched::test {

/// Deterministic random workload for property tests.
inline std::vector<ProcessSpec> randomWorkload(std::uint32_t seed, int n, int maxBursts = 5) {
    std::mt19937 rng(seed);
    std::uniform_int_distribution<SimTime> arrival(0, 50), cpu(1, 12), io(1, 10);
    std::uniform_int_distribution<int> nb(0, maxBursts / 2), prio(0, 9), cat(0, 2);
    const char* cats[] = {"system", "interactive", "batch"};
    std::vector<ProcessSpec> out;
    for (int i = 0; i < n; ++i) {
        std::vector<SimTime> bursts{cpu(rng)};
        const int extra = nb(rng);
        for (int k = 0; k < extra; ++k) {
            bursts.push_back(io(rng));
            bursts.push_back(cpu(rng));
        }
        out.push_back(proc("P" + std::to_string(i + 1), arrival(rng), bursts, prio(rng), cats[cat(rng)]));
    }
    return out;
}

}  // namespace sched::test
