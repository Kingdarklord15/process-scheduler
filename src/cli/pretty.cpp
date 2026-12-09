#include "pretty.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <map>
#include <sstream>

namespace sched::cli {

namespace {

std::string fixed(double v, int prec = 2) {
    std::ostringstream os;
    os << std::fixed << std::setprecision(prec) << v;
    return os.str();
}

std::string repeat(const char* s, std::size_t n) {
    std::string out;
    for (std::size_t i = 0; i < n; ++i) out += s;
    return out;
}

const std::string& nameOf(const SimulationResult& r, Pid pid) {
    static const std::string unknown = "?";
    return pid >= 1 && static_cast<std::size_t>(pid) <= r.processes.size()
               ? r.processes[static_cast<std::size_t>(pid - 1)].name
               : unknown;
}

}  // namespace

// ---- Table -------------------------------------------------------------------------

Table::Table(std::vector<std::string> headers, std::vector<bool> rightAlign)
    : headers_(std::move(headers)), right_(std::move(rightAlign)) {
    right_.resize(headers_.size(), false);
}

void Table::add(std::vector<std::string> row) {
    row.resize(headers_.size());
    rows_.push_back(std::move(row));
}

std::string Table::render(const Style& st) const {
    std::vector<std::size_t> w(headers_.size());
    for (std::size_t c = 0; c < w.size(); ++c) {
        w[c] = displayWidth(headers_[c]);
        for (const auto& r : rows_) w[c] = std::max(w[c], displayWidth(r[c]));
    }
    const bool u = st.unicode;
    auto border = [&](const char* l, const char* m, const char* r) {
        std::string s = st.dim(l);
        for (std::size_t c = 0; c < w.size(); ++c) {
            s += st.dim(repeat(u ? "─" : "-", w[c] + 2));
            s += st.dim(c + 1 < w.size() ? m : r);
        }
        return s + '\n';
    };
    auto line = [&](const std::vector<std::string>& cells, bool head) {
        std::string s = st.dim(st.vline());
        for (std::size_t c = 0; c < w.size(); ++c) {
            const std::string cell = pad(cells[c], w[c], right_[c]);
            s += ' ' + (head ? st.bold(cell) : cell) + ' ' + st.dim(st.vline());
        }
        return s + '\n';
    };
    std::string out = border(u ? "┌" : "+", u ? "┬" : "+", u ? "┐" : "+");
    out += line(headers_, true);
    out += border(u ? "├" : "+", u ? "┼" : "+", u ? "┤" : "+");
    for (const auto& r : rows_) out += line(r, false);
    out += border(u ? "└" : "+", u ? "┴" : "+", u ? "┘" : "+");
    return out;
}

// ---- small pieces --------------------------------------------------------------------

std::string section(const Style& st, const std::string& title) {
    const std::size_t len = std::min<std::size_t>(static_cast<std::size_t>(st.width), 100);
    const std::size_t rest = len > title.size() + 4 ? len - title.size() - 4 : 3;
    return "\n" + st.paint(repeat(st.heavy(), 2) + " " + title + " " + repeat(st.heavy(), rest), "1;36") + "\n";
}

std::string ok(const Style& st, const std::string& msg) { return st.green(st.check()) + " " + msg + "\n"; }

std::string meter(const Style& st, double pct, int width) {
    pct = std::clamp(pct, 0.0, 100.0);
    const int filled = static_cast<int>(std::lround(pct / 100.0 * width));
    const std::string code = pct >= 80 ? "32" : pct >= 50 ? "33" : "31";
    return st.paint(repeat(st.full(), static_cast<std::size_t>(filled)), code) +
           st.dim(repeat(st.light(), static_cast<std::size_t>(width - filled))) + ' ' + fixed(pct, 1) + "%";
}

// ---- Gantt ------------------------------------------------------------------------------

std::string prettyGantt(const SimulationResult& r, const Style& st) {
    const SimTime span = std::max<SimTime>(1, r.summary.makespan);
    const int avail = std::max(30, std::min(st.width, 140) - 10);
    const double scale = std::min(3.0, static_cast<double>(avail) / static_cast<double>(span));
    auto col = [&](SimTime t) { return static_cast<std::size_t>(std::lround(static_cast<double>(t) * scale)); };
    const std::size_t width = std::max<std::size_t>(1, col(span));

    std::ostringstream os;
    for (int core = 0; core < r.cores; ++core) {
        // owner[c]: pid running in column c, 0 = switch, -1 = idle
        std::vector<Pid> owner(width, -1);
        for (const auto& g : r.gantt) {
            if (g.core != core) continue;
            const std::size_t a = std::min(col(g.start), width - 1);
            const std::size_t b = std::min(std::max(col(g.end), a + 1), width);
            for (std::size_t c = a; c < b; ++c) owner[c] = g.kind == GanttSlice::Kind::Run ? g.pid : 0;
        }
        std::string row;
        for (std::size_t c = 0; c < width;) {
            std::size_t e = c;
            while (e < width && owner[e] == owner[c]) ++e;
            const std::size_t len = e - c;
            if (owner[c] == -1) {
                row += st.dim(repeat(st.dot(), len));
            } else if (owner[c] == 0) {
                row += st.paint(repeat(st.light(), len), "2;37");
            } else {
                const std::string& name = nameOf(r, owner[c]);
                std::string body;
                if (st.color) {
                    body = len >= name.size() ? pad(std::string((len - name.size()) / 2, ' ') + name, len)
                                              : std::string(len, ' ');
                    row += st.paint(body, st.processBg(owner[c]));
                } else {
                    body = repeat(st.full(), len);
                    if (len >= name.size() + 2) {
                        // overwrite the middle with the name (ASCII-safe: rebuild)
                        const std::size_t left = (len - name.size()) / 2;
                        body = repeat(st.full(), left) + name + repeat(st.full(), len - left - name.size());
                    }
                    row += body;
                }
            }
            c = e;
        }
        os << ' ' << st.bold("core " + std::to_string(core)) << ' ' << st.dim(st.vline()) << row
           << st.dim(st.vline()) << '\n';
    }
    // axis
    std::vector<SimTime> marks{0, span};
    for (const auto& g : r.gantt) {
        marks.push_back(g.start);
        marks.push_back(g.end);
    }
    std::sort(marks.begin(), marks.end());
    marks.erase(std::unique(marks.begin(), marks.end()), marks.end());
    std::string axis(width + 20, ' ');
    std::size_t next = 0;
    const std::size_t origin = 9;
    for (SimTime t : marks) {
        const std::string s = std::to_string(t);
        const std::size_t pos = origin + col(t);
        if (pos < next || pos + s.size() > axis.size()) continue;
        axis.replace(pos, s.size(), s);
        next = pos + s.size() + 1;
    }
    while (!axis.empty() && axis.back() == ' ') axis.pop_back();
    os << st.dim(axis) << '\n';
    // legend
    std::string legend = " ";
    std::size_t used = 1;
    for (const auto& p : r.processes) {
        const std::string item = (st.color ? st.paint("  ", st.processBg(p.pid)) : std::string(st.full())) + " " + p.name;
        const std::size_t w = displayWidth(item) + 2;
        if (used + w > static_cast<std::size_t>(st.width) && used > 1) {
            legend += "\n ";
            used = 1;
        }
        legend += item + "  ";
        used += w;
        if (r.processes.size() > 40 && p.pid >= 40) {
            legend += st.dim("… " + std::to_string(r.processes.size() - 40) + " more");
            break;
        }
    }
    os << legend << "  " << st.paint(st.light(), "2;37") << st.dim(" context switch  ") << st.dim(st.dot())
       << st.dim(" idle") << '\n';
    if (scale < 1.0) os << st.dim(" (1 column ≈ " + fixed(1.0 / scale, 1) + " ticks)") << '\n';
    return os.str();
}

// ---- tables ------------------------------------------------------------------------------

std::string prettyResults(const SimulationResult& r, const Style& st) {
    Table t({"PID", "Name", "Arrive", "Prio", "CPU", "I/O", "Finish", "Turnaround", "Waiting", "Response", "Switches",
             "Preempt", "Status"},
            {true, false, true, true, true, true, true, true, true, true, true, true, false});
    for (const auto& p : r.processes) {
        std::string status = p.killed ? st.red("killed") : !p.finished ? st.red("unfinished")
                             : p.starved ? st.yellow("starved") : st.green("done");
        t.add({std::to_string(p.pid), st.paint(p.name, st.processFg(p.pid)), std::to_string(p.arrival),
               std::to_string(p.priority), std::to_string(p.totalCpu), std::to_string(p.totalIo),
               p.finished ? std::to_string(p.completion) : "-", std::to_string(p.turnaround), std::to_string(p.waiting),
               std::to_string(p.response), std::to_string(p.contextSwitches), std::to_string(p.preemptions), status});
    }
    return t.render(st);
}

std::string prettySummary(const SimulationResult& r, const Style& st) {
    const Summary& s = r.summary;
    std::ostringstream os;
    auto kv = [&](const std::string& k, const std::string& v) { os << "  " << st.dim(pad(k, 22)) << st.bold(v) << '\n'; };
    kv("Algorithm", r.algorithm);
    kv("Cores / switch cost", std::to_string(r.cores) + " / " + std::to_string(r.contextSwitchCost) + " tick(s)");
    kv("Processes / makespan", std::to_string(s.completed) + " of " + std::to_string(s.processes) + " finished / " +
                                   std::to_string(s.makespan) + " ticks");
    os << '\n';
    kv("Avg waiting time", fixed(s.avgWaiting));
    kv("Avg turnaround time", fixed(s.avgTurnaround));
    kv("Avg response time", fixed(s.avgResponse));
    kv("Max waiting time", std::to_string(s.maxWaiting));
    kv("Throughput", fixed(s.throughput, 4) + " proc/tick");
    kv("Context switches", std::to_string(s.contextSwitches) + "  (" + std::to_string(s.preemptions) + " preemptions, " +
                               std::to_string(s.migrations) + " migrations)");
    kv("Fairness (Jain)", fixed(s.fairness, 3) + (s.fairness > 0.9 ? "  fair" : s.fairness > 0.6 ? "  uneven" : "  unfair"));
    if (s.starved) kv("Starved processes", st.yellow(std::to_string(s.starved)));
    if (s.killed) kv("Killed (deadlock)", st.red(std::to_string(s.killed)));
    os << '\n' << "  " << st.dim(pad("CPU utilization", 22)) << meter(st, s.cpuUtilization) << '\n';
    if (s.switchOverheadPct > 0) {
        os << "  " << st.dim(pad("Switch overhead", 22))
           << st.paint(repeat(st.full(), static_cast<std::size_t>(std::lround(s.switchOverheadPct / 5))), "35") << ' '
           << fixed(s.switchOverheadPct, 1) << "%\n";
    }
    if (r.coreStats.size() > 1) {
        for (const auto& c : r.coreStats) {
            os << "  " << st.dim(pad("  core " + std::to_string(c.core), 22)) << meter(st, c.utilization) << '\n';
        }
    }
    return os.str();
}

std::string prettyLog(const SimulationResult& r, const Style& st, std::size_t maxLines) {
    using K = LogEntry::Kind;
    std::ostringstream os;
    std::size_t n = 0;
    for (const auto& e : r.log) {
        if (n++ == maxLines) {
            os << st.dim("  … " + std::to_string(r.log.size() - maxLines) + " more events (use --log N)") << '\n';
            break;
        }
        std::string kind = toString(e.kind);
        std::string code = "37";
        switch (e.kind) {
            case K::Arrival: code = "36"; break;
            case K::Dispatch: code = "32"; break;
            case K::Exit: code = "1;32"; break;
            case K::Preempt: case K::SliceExpired: code = "33"; break;
            case K::Block: case K::IoComplete: code = "34"; break;
            case K::SwitchStart: case K::SliceRenewed: code = "2"; break;
            case K::Deadlock: case K::Killed: code = "1;31"; break;
            case K::ResourceWait: case K::ResourcePreempted: code = "31"; break;
            case K::ResourceAcquire: case K::ResourceGranted: case K::ResourceRelease: code = "35"; break;
            case K::PriorityChange: case K::PriorityInherit: case K::PriorityRestore: code = "35"; break;
            default: break;
        }
        std::string detail;
        if (e.core) detail += "core " + std::to_string(*e.core) + "  ";
        if (e.kind == K::Block) detail += "I/O for " + std::to_string(e.value);
        if (e.kind == K::SwitchStart) detail += "cost " + std::to_string(e.value);
        if (e.kind == K::PriorityChange || e.kind == K::PriorityInherit || e.kind == K::PriorityRestore) {
            detail += "priority " + std::to_string(e.value);
        }
        os << "  " << st.dim(pad("t=" + std::to_string(e.time), 9)) << st.paint(pad(kind, 12), code)
           << st.paint(pad(nameOf(r, e.pid), 10), st.processFg(e.pid)) << st.dim(detail) << '\n';
    }
    return os.str();
}

std::string prettyComparison(const std::vector<SimulationResult>& runs, const Style& st) {
    struct Col {
        const char* name;
        double (*get)(const SimulationResult&);
        bool lowIsGood;
        int prec;
    };
    const std::vector<Col> cols{
        {"Avg wait", [](const SimulationResult& r) { return r.summary.avgWaiting; }, true, 2},
        {"Avg turnaround", [](const SimulationResult& r) { return r.summary.avgTurnaround; }, true, 2},
        {"Avg response", [](const SimulationResult& r) { return r.summary.avgResponse; }, true, 2},
        {"CPU %", [](const SimulationResult& r) { return r.summary.cpuUtilization; }, false, 1},
        {"Switches", [](const SimulationResult& r) { return static_cast<double>(r.summary.contextSwitches); }, true, 0},
        {"Max wait", [](const SimulationResult& r) { return static_cast<double>(r.summary.maxWaiting); }, true, 0},
        {"Fairness", [](const SimulationResult& r) { return r.summary.fairness; }, false, 3},
    };
    std::vector<std::string> headers{"Algorithm"};
    std::vector<bool> right{false};
    for (const auto& c : cols) {
        headers.emplace_back(c.name);
        right.push_back(true);
    }
    headers.emplace_back("Avg wait (relative)");
    right.push_back(false);
    Table t(headers, right);
    double maxWait = 0;
    for (const auto& r : runs) maxWait = std::max(maxWait, r.summary.avgWaiting);
    for (const auto& r : runs) {
        std::vector<std::string> row{st.bold(r.algorithm)};
        for (const auto& c : cols) {
            double best = c.get(runs[0]), worst = best;
            for (const auto& o : runs) {
                const double v = c.get(o);
                best = c.lowIsGood ? std::min(best, v) : std::max(best, v);
                worst = c.lowIsGood ? std::max(worst, v) : std::min(worst, v);
            }
            const double v = c.get(r);
            std::string text = fixed(v, c.prec);
            if (best != worst && v == best) text = st.paint(text, "1;32");
            else if (best != worst && v == worst) text = st.red(text);
            row.push_back(text);
        }
        const int bar = maxWait > 0 ? static_cast<int>(std::lround(r.summary.avgWaiting / maxWait * 16)) : 0;
        row.push_back(st.cyan(repeat(st.full(), static_cast<std::size_t>(bar))));
        t.add(row);
    }
    return t.render(st) + st.dim("  green = best in column, red = worst") + "\n";
}

std::string prettyTrace(const InstantSnapshot& snap, const std::vector<std::string>& names, const Style& st) {
    auto nm = [&](Pid p) { return names.at(static_cast<std::size_t>(p - 1)); };
    std::ostringstream os;
    os << ' ' << st.dim(pad("t=" + std::to_string(snap.time), 8));
    for (const auto& c : snap.cores) {
        std::string cell;
        if (!c.pid) {
            cell = st.dim(pad("idle", 10));
        } else if (std::string(c.mode) == "switching") {
            cell = st.paint(pad(st.arrow() + std::string(" ") + nm(*c.pid), 10), "2");
        } else {
            cell = st.paint(pad(nm(*c.pid), 10), st.processFg(*c.pid));
        }
        os << st.dim("c" + std::to_string(c.id) + " ") << cell << ' ';
    }
    os << st.dim("ready ") << '[';
    for (std::size_t i = 0; i < snap.readyQueue.size() && i < 12; ++i) {
        os << (i ? " " : "") << st.paint(nm(snap.readyQueue[i]), st.processFg(snap.readyQueue[i]));
    }
    if (snap.readyQueue.size() > 12) os << st.dim(" +" + std::to_string(snap.readyQueue.size() - 12));
    os << ']';
    std::string waiting;
    int done = 0;
    for (const auto& [pid, s] : snap.states) {
        if (s == ProcessState::Waiting) waiting += (waiting.empty() ? "" : " ") + nm(pid);
        done += s == ProcessState::Terminated;
    }
    if (!waiting.empty()) os << st.blue("  waiting [" + waiting + "]");
    os << st.dim("  done " + std::to_string(done) + "/" + std::to_string(snap.states.size())) << '\n';
    return os.str();
}

}  // namespace sched::cli
