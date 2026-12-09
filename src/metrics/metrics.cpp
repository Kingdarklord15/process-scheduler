#include "metrics/metrics.hpp"

#include <algorithm>

namespace sched {

const char* toString(LogEntry::Kind k) noexcept {
    using K = LogEntry::Kind;
    switch (k) {
        case K::Arrival:           return "ARRIVE";
        case K::AdmissionDeferred: return "DEFER";
        case K::SwitchStart:       return "SWITCH";
        case K::Dispatch:          return "RUN";
        case K::Preempt:           return "PREEMPT";
        case K::SliceExpired:      return "QUANTUM";
        case K::SliceRenewed:      return "RENEW";
        case K::Block:             return "BLOCK";
        case K::IoComplete:        return "IO_DONE";
        case K::Exit:              return "EXIT";
        case K::PriorityChange:    return "PRIORITY";
    }
    return "?";
}

double jainIndex(const std::vector<double>& values) {
    if (values.empty()) return 1.0;
    double sum = 0;
    double sumSq = 0;
    for (double v : values) {
        sum += v;
        sumSq += v * v;
    }
    if (sumSq == 0) return 1.0;
    return (sum * sum) / (static_cast<double>(values.size()) * sumSq);
}

Summary summarize(const std::vector<ProcessResult>& processes, const std::vector<CoreResult>& cores,
                  SimTime makespan) {
    Summary s;
    s.processes = processes.size();
    s.makespan = makespan;
    if (processes.empty()) return s;

    double w = 0, t = 0, r = 0;
    std::vector<double> slowdown;
    slowdown.reserve(processes.size());
    for (const auto& p : processes) {
        w += static_cast<double>(p.waiting);
        t += static_cast<double>(p.turnaround);
        r += static_cast<double>(p.response);
        s.contextSwitches += p.contextSwitches;
        s.preemptions += p.preemptions;
        s.migrations += p.migrations;
        s.maxWaiting = std::max(s.maxWaiting, p.waiting);
        s.maxReadyWait = std::max(s.maxReadyWait, p.maxReadyWait);
        if (p.starved) ++s.starved;
        slowdown.push_back(static_cast<double>(p.turnaround) /
                           static_cast<double>(p.totalCpu + p.totalIo));
    }
    const auto n = static_cast<double>(processes.size());
    s.avgWaiting = w / n;
    s.avgTurnaround = t / n;
    s.avgResponse = r / n;
    s.fairness = jainIndex(slowdown);

    SimTime busy = 0, sw = 0;
    for (const auto& c : cores) {
        busy += c.busy;
        sw += c.switching;
    }
    if (makespan > 0 && !cores.empty()) {
        const double capacity = static_cast<double>(makespan) * static_cast<double>(cores.size());
        s.cpuUtilization = 100.0 * static_cast<double>(busy) / capacity;
        s.switchOverheadPct = 100.0 * static_cast<double>(sw) / capacity;
        s.throughput = n / static_cast<double>(makespan);
    }
    return s;
}

}  // namespace sched
