#include "metrics/report.hpp"

#include <algorithm>
#include <cstdio>
#include <iomanip>
#include <map>
#include <sstream>

namespace sched {

namespace {

std::string fixed(double v, int prec = 2) {
    std::ostringstream os;
    os << std::fixed << std::setprecision(prec) << v;
    return os.str();
}

std::string pname(const SimulationResult& r, Pid pid) {
    for (const auto& p : r.processes) {
        if (p.pid == pid) return p.name;
    }
    return "P" + std::to_string(pid);
}

}  // namespace

std::string renderProcessTable(const SimulationResult& r) {
    std::ostringstream os;
    os << std::left << std::setw(5) << "PID" << std::setw(10) << "Name" << std::setw(8) << "Arrive"
       << std::setw(6) << "Prio" << std::setw(6) << "CPU" << std::setw(6) << "IO" << std::setw(7)
       << "Finish" << std::setw(6) << "TAT" << std::setw(6) << "Wait" << std::setw(6) << "Resp"
       << std::setw(5) << "CS" << std::setw(6) << "Pre" << "Starved\n";
    for (const auto& p : r.processes) {
        os << std::left << std::setw(5) << p.pid << std::setw(10) << p.name << std::setw(8) << p.arrival
           << std::setw(6) << p.priority << std::setw(6) << p.totalCpu << std::setw(6) << p.totalIo
           << std::setw(7) << p.completion << std::setw(6) << p.turnaround << std::setw(6) << p.waiting
           << std::setw(6) << p.response << std::setw(5) << p.contextSwitches << std::setw(6)
           << p.preemptions << (p.starved ? "yes" : "-") << '\n';
    }
    return os.str();
}

std::string renderSummary(const SimulationResult& r) {
    const Summary& s = r.summary;
    std::ostringstream os;
    os << "Algorithm            : " << r.algorithm << '\n'
       << "Cores / switch cost  : " << r.cores << " / " << r.contextSwitchCost << '\n'
       << "Processes / makespan : " << s.processes << " / " << s.makespan << '\n'
       << "Avg waiting time     : " << fixed(s.avgWaiting) << '\n'
       << "Avg turnaround time  : " << fixed(s.avgTurnaround) << '\n'
       << "Avg response time    : " << fixed(s.avgResponse) << '\n'
       << "CPU utilization      : " << fixed(s.cpuUtilization) << " %\n"
       << "Switch overhead      : " << fixed(s.switchOverheadPct) << " %\n"
       << "Throughput           : " << fixed(s.throughput, 4) << " proc/tick\n"
       << "Context switches     : " << s.contextSwitches << '\n'
       << "Preemptions          : " << s.preemptions << '\n'
       << "Migrations           : " << s.migrations << '\n'
       << "Max waiting time     : " << s.maxWaiting << '\n'
       << "Starved processes    : " << s.starved << '\n'
       << "Fairness (Jain)      : " << fixed(s.fairness, 3) << '\n';
    for (const auto& c : r.coreStats) {
        os << "  core " << c.core << ": busy " << c.busy << ", switching " << c.switching << ", idle "
           << c.idle << " (" << fixed(c.utilization, 1) << " %)\n";
    }
    return os.str();
}

std::string renderGanttList(const SimulationResult& r) {
    std::ostringstream os;
    for (int core = 0; core < r.cores; ++core) {
        os << "Core " << core << ":";
        SimTime cursor = 0;
        for (const auto& g : r.gantt) {
            if (g.core != core) continue;
            if (g.start > cursor) os << " [" << cursor << "-" << g.start << " idle]";
            os << " [" << g.start << "-" << g.end << ' '
               << (g.kind == GanttSlice::Kind::Switch ? "cs>" : "") << pname(r, g.pid) << ']';
            cursor = g.end;
        }
        os << '\n';
    }
    return os.str();
}

std::string renderGantt(const SimulationResult& r) {
    // Columns per tick: up to 3 for short runs (room for labels), scaled
    // down to fit ~110 columns for long ones.
    const SimTime span = std::max<SimTime>(1, r.summary.makespan);
    const double scale = std::clamp(110.0 / static_cast<double>(span), 0.05, 3.0);
    auto col = [&](SimTime t) { return static_cast<std::size_t>(static_cast<double>(t) * scale + 0.5); };
    const std::size_t width = col(span);
    std::ostringstream os;
    for (int core = 0; core < r.cores; ++core) {
        std::string bar(width, '.');
        for (const auto& g : r.gantt) {
            if (g.core != core) continue;
            const std::size_t a = col(g.start);
            const std::size_t b = std::min(bar.size(), std::max(col(g.end), a + 1));
            if (g.kind == GanttSlice::Kind::Switch) {
                for (std::size_t i = a; i < b; ++i) bar[i] = '~';
                continue;
            }
            for (std::size_t i = a; i < b; ++i) bar[i] = '=';
            bar[a] = '|';
            const std::string label = pname(r, g.pid);
            if (b - a > label.size()) {
                const std::size_t off = a + 1 + (b - a - 1 - label.size()) / 2;
                bar.replace(off, label.size(), label);
            }
        }
        os << "Core " << core << " " << bar << "|\n";
    }
    // Time axis: label slice boundaries where they do not collide.
    std::vector<SimTime> points{0, span};
    for (const auto& g : r.gantt) {
        points.push_back(g.start);
        points.push_back(g.end);
    }
    std::sort(points.begin(), points.end());
    points.erase(std::unique(points.begin(), points.end()), points.end());
    std::string axis(width + 16, ' ');
    std::size_t nextFree = 0;
    for (SimTime t : points) {
        const std::string s = std::to_string(t);
        const std::size_t pos = 7 + col(t);
        if (pos < nextFree) continue;
        axis.replace(pos, s.size(), s);
        nextFree = pos + s.size() + 1;
    }
    while (!axis.empty() && axis.back() == ' ') axis.pop_back();
    os << axis << "\n(| start of a run slice, ~ context switch, . idle)\n";
    return os.str();
}

std::string renderLog(const SimulationResult& r, std::size_t maxLines) {
    std::ostringstream os;
    std::size_t n = 0;
    for (const auto& e : r.log) {
        if (n++ == maxLines) {
            os << "... (" << r.log.size() - maxLines << " more)\n";
            break;
        }
        os << "t=" << std::left << std::setw(6) << e.time << std::setw(9) << toString(e.kind)
           << std::setw(8) << pname(r, e.pid);
        if (e.core) os << "core " << *e.core << ' ';
        using K = LogEntry::Kind;
        if (e.kind == K::Block) os << "io=" << e.value;
        if (e.kind == K::SwitchStart) os << "cost=" << e.value;
        if (e.kind == K::PriorityChange) os << "priority=" << e.value;
        os << '\n';
    }
    return os.str();
}

std::string renderComparison(const std::vector<SimulationResult>& runs) {
    std::ostringstream os;
    os << std::left << std::setw(42) << "Algorithm" << std::setw(9) << "AvgWait" << std::setw(9)
       << "AvgTAT" << std::setw(9) << "AvgResp" << std::setw(8) << "CPU%" << std::setw(10)
       << "Thruput" << std::setw(6) << "CS" << std::setw(6) << "Pre" << std::setw(8) << "MaxWait"
       << "Fair\n";
    for (const auto& r : runs) {
        const Summary& s = r.summary;
        const std::string name = r.algorithm.size() >= 41 ? r.algorithm.substr(0, 39) + "~" : r.algorithm;
        os << std::left << std::setw(42) << name << std::setw(9) << fixed(s.avgWaiting)
           << std::setw(9) << fixed(s.avgTurnaround) << std::setw(9) << fixed(s.avgResponse)
           << std::setw(8) << fixed(s.cpuUtilization, 1) << std::setw(10) << fixed(s.throughput, 4)
           << std::setw(6) << s.contextSwitches << std::setw(6) << s.preemptions << std::setw(8)
           << s.maxWaiting << fixed(s.fairness, 3) << '\n';
    }
    return os.str();
}

std::string processesCsv(const SimulationResult& r) {
    std::ostringstream os;
    os << "algorithm,pid,name,category,arrival,priority,cpu,io,completion,first_run,turnaround,"
          "waiting,response,ready_time,max_ready_wait,switch_overhead,dispatches,context_switches,"
          "preemptions,migrations,starved\n";
    for (const auto& p : r.processes) {
        os << '"' << r.algorithm << "\"," << p.pid << ',' << p.name << ',' << p.category << ','
           << p.arrival << ',' << p.priority << ',' << p.totalCpu << ',' << p.totalIo << ','
           << p.completion << ',' << p.firstRun << ',' << p.turnaround << ',' << p.waiting << ','
           << p.response << ',' << p.readyTime << ',' << p.maxReadyWait << ',' << p.switchOverhead
           << ',' << p.dispatches << ',' << p.contextSwitches << ',' << p.preemptions << ','
           << p.migrations << ',' << (p.starved ? 1 : 0) << '\n';
    }
    return os.str();
}

std::string ganttCsv(const SimulationResult& r) {
    std::ostringstream os;
    os << "algorithm,core,kind,pid,name,start,end\n";
    for (const auto& g : r.gantt) {
        os << '"' << r.algorithm << "\"," << g.core << ','
           << (g.kind == GanttSlice::Kind::Run ? "run" : "switch") << ',' << g.pid << ','
           << pname(r, g.pid) << ',' << g.start << ',' << g.end << '\n';
    }
    return os.str();
}

std::string comparisonCsv(const std::vector<SimulationResult>& runs) {
    std::ostringstream os;
    os << "algorithm,cores,switch_cost,processes,makespan,avg_waiting,avg_turnaround,avg_response,"
          "cpu_utilization,switch_overhead_pct,throughput,context_switches,preemptions,migrations,"
          "max_waiting,starved,fairness\n";
    for (const auto& r : runs) {
        const Summary& s = r.summary;
        os << '"' << r.algorithm << "\"," << r.cores << ',' << r.contextSwitchCost << ','
           << s.processes << ',' << s.makespan << ',' << fixed(s.avgWaiting, 4) << ','
           << fixed(s.avgTurnaround, 4) << ',' << fixed(s.avgResponse, 4) << ','
           << fixed(s.cpuUtilization, 4) << ',' << fixed(s.switchOverheadPct, 4) << ','
           << fixed(s.throughput, 6) << ',' << s.contextSwitches << ',' << s.preemptions << ','
           << s.migrations << ',' << s.maxWaiting << ',' << s.starved << ',' << fixed(s.fairness, 4)
           << '\n';
    }
    return os.str();
}

namespace {
std::string jstr(const std::string& s) {
    std::string o = "\"";
    for (char c : s) {
        switch (c) {
            case '"': o += "\\\""; break;
            case '\\': o += "\\\\"; break;
            case '\n': o += "\\n"; break;
            default:
                if (static_cast<unsigned char>(c) < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof buf, "\\u%04x", c);
                    o += buf;
                } else {
                    o += c;
                }
        }
    }
    return o + "\"";
}
}  // namespace

std::string resultJson(const SimulationResult& r) {
    const Summary& s = r.summary;
    std::ostringstream os;
    os << std::setprecision(10);
    os << "{\"algorithm\":" << jstr(r.algorithm) << ",\"cores\":" << r.cores
       << ",\"contextSwitchCost\":" << r.contextSwitchCost << ",\"stoppedOnDeadlock\":"
       << (r.stoppedOnDeadlock ? "true" : "false") << ",\"summary\":{\"processes\":" << s.processes
       << ",\"completed\":" << s.completed << ",\"killed\":" << s.killed << ",\"makespan\":" << s.makespan
       << ",\"avgWaiting\":" << s.avgWaiting << ",\"avgTurnaround\":" << s.avgTurnaround
       << ",\"avgResponse\":" << s.avgResponse << ",\"cpuUtilization\":" << s.cpuUtilization
       << ",\"switchOverheadPct\":" << s.switchOverheadPct << ",\"throughput\":" << s.throughput
       << ",\"contextSwitches\":" << s.contextSwitches << ",\"preemptions\":" << s.preemptions
       << ",\"migrations\":" << s.migrations << ",\"maxWaiting\":" << s.maxWaiting
       << ",\"starved\":" << s.starved << ",\"fairness\":" << s.fairness << "},\"processes\":[";
    for (std::size_t i = 0; i < r.processes.size(); ++i) {
        const auto& p = r.processes[i];
        os << (i ? "," : "") << "{\"pid\":" << p.pid << ",\"name\":" << jstr(p.name) << ",\"category\":"
           << jstr(p.category) << ",\"arrival\":" << p.arrival << ",\"priority\":" << p.priority
           << ",\"cpu\":" << p.totalCpu << ",\"io\":" << p.totalIo << ",\"completion\":" << p.completion
           << ",\"turnaround\":" << p.turnaround << ",\"waiting\":" << p.waiting << ",\"response\":"
           << p.response << ",\"contextSwitches\":" << p.contextSwitches << ",\"preemptions\":"
           << p.preemptions << ",\"finished\":" << (p.finished ? "true" : "false") << ",\"killed\":"
           << (p.killed ? "true" : "false") << ",\"starved\":" << (p.starved ? "true" : "false") << "}";
    }
    os << "],\"coreStats\":[";
    for (std::size_t i = 0; i < r.coreStats.size(); ++i) {
        const auto& c = r.coreStats[i];
        os << (i ? "," : "") << "{\"core\":" << c.core << ",\"busy\":" << c.busy << ",\"switching\":"
           << c.switching << ",\"idle\":" << c.idle << ",\"utilization\":" << c.utilization << "}";
    }
    os << "],\"gantt\":[";
    for (std::size_t i = 0; i < r.gantt.size(); ++i) {
        const auto& g = r.gantt[i];
        os << (i ? "," : "") << "{\"core\":" << g.core << ",\"kind\":\""
           << (g.kind == GanttSlice::Kind::Run ? "run" : "switch") << "\",\"pid\":" << g.pid
           << ",\"start\":" << g.start << ",\"end\":" << g.end << "}";
    }
    os << "],\"deadlocks\":[";
    for (std::size_t i = 0; i < r.deadlocks.size(); ++i) {
        const auto& d = r.deadlocks[i];
        os << (i ? "," : "") << "{\"time\":" << d.time << ",\"action\":" << jstr(d.action) << ",\"processes\":[";
        for (std::size_t k = 0; k < d.processes.size(); ++k) os << (k ? "," : "") << d.processes[k];
        os << "],\"victims\":[";
        for (std::size_t k = 0; k < d.victims.size(); ++k) os << (k ? "," : "") << d.victims[k];
        os << "]}";
    }
    os << "],\"log\":[";
    const std::size_t maxLog = 20000;  // keep exported files small
    for (std::size_t i = 0; i < r.log.size() && i < maxLog; ++i) {
        const auto& e = r.log[i];
        os << (i ? "," : "") << "{\"t\":" << e.time << ",\"kind\":\"" << toString(e.kind) << "\",\"pid\":" << e.pid
           << ",\"core\":" << (e.core ? std::to_string(*e.core) : "null") << ",\"value\":" << e.value << "}";
    }
    os << "],\"logTruncated\":" << (r.log.size() > maxLog ? "true" : "false") << "}\n";
    return os.str();
}

}  // namespace sched
