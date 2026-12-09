#include "commands.hpp"

#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <map>
#include <sstream>

#include "cpu/concurrent_executor.hpp"
#include "metrics/html_report.hpp"
#include "metrics/report.hpp"
#include "resources/deadlock.hpp"
#include "scheduler/policy_factory.hpp"
#include "pretty.hpp"
#include "session.hpp"
#include "style.hpp"
#include "workload/workload_generator.hpp"

namespace sched::cli {

namespace fs = std::filesystem;

namespace {

Style& globalStyle() {
    static Style s = Style::detect();
    return s;
}

using K = ResourceAction::Kind;

const Style& style() { return globalStyle(); }

void requireWorkload(const Session& s) {
    if (s.processes.empty()) {
        throw std::invalid_argument("no processes yet: add some with 'scheduler create ...' or 'scheduler generate ...'");
    }
}

std::vector<std::string> splitList(const std::string& s, char sep) {
    std::vector<std::string> out;
    std::stringstream ss(s);
    std::string item;
    while (std::getline(ss, item, sep)) {
        if (!item.empty()) out.push_back(item);
    }
    return out;
}

void checkToken(const std::string& what, const std::string& v) {
    if (v.empty() || v.find_first_of(" \t\n,@#") != std::string::npos) {
        throw std::invalid_argument(what + " must be non-empty and contain no spaces, commas, '@' or '#'");
    }
}

SimulationResult simulateSession(const Session& s, const std::string& policy, bool log,
                                 std::function<void(const InstantSnapshot&)> observer = {}) {
    EngineConfig cfg = s.engineConfig();
    cfg.recordLog = log;
    SimulationEngine engine(cfg, makePolicy(policy));
    for (const auto& p : s.processes) engine.addProcess(p);
    if (observer) engine.setObserver(std::move(observer));
    return engine.run();
}

std::string workloadTable(const Session& s) {
    const Style& st = style();
    Table t({"PID", "Name", "Arrive", "Prio", "Category", "Bursts (CPU IO CPU ...)", "Resources"},
            {true, false, true, true, false, false, false});
    Pid pid = 1;
    for (const auto& p : s.processes) {
        std::string res;
        for (const auto& a : p.resources) {
            res += std::string(a.kind == K::Acquire ? "+" : "-") + s.resources.at(static_cast<std::size_t>(a.resource)).first +
                   "@" + std::to_string(a.atCpu) + " ";
        }
        t.add({std::to_string(pid), st.paint(p.name, st.processFg(pid)), std::to_string(p.arrivalTime),
               std::to_string(p.priority), p.category, p.bursts.toString(), res.empty() ? st.dim("-") : res});
        ++pid;
    }
    return t.render(st);
}

std::string settings(const Session& s) {
    const Style& st = style();
    std::ostringstream os;
    auto kv = [&](const std::string& k, const std::string& v) { os << "  " << st.dim(pad(k, 18)) << v << '\n'; };
    kv("Algorithm", st.bold(makePolicy(s.effectivePolicy())->name()) + st.dim("  (" + s.algorithm + ")"));
    kv("Cores", std::to_string(s.cores) +
                    (s.perCore ? std::string(" with per-core queues") + (s.steal ? ", work stealing" : "") +
                                     (s.balance ? ", balancing every " + std::to_string(s.balance) : "")
                               : std::string(" sharing one ready queue")));
    kv("Context switch", std::to_string(s.switchCost) + " tick(s)" + (s.chargeInitialDispatch ? "" : ", first load free"));
    kv("Memory", s.memory ? std::to_string(s.memory) + " KB" : std::string("unlimited"));
    std::string res;
    for (const auto& [n, c] : s.resources) res += n + "(" + std::to_string(c) + ") ";
    kv("Resources", res.empty() ? std::string("none") : res);
    kv("Deadlocks", toString(s.deadlock));
    kv("Priority inherit.", s.inheritance ? "on" : "off");
    kv("Starvation limit", s.starvation ? std::to_string(s.starvation) : std::string("off"));
    kv("Processes", std::to_string(s.processes.size()));
    return os.str();
}

std::string deadlockReport(const SimulationResult& r) {
    std::ostringstream os;
    for (const auto& d : r.deadlocks) {
        const Style& stl = style();
        os << stl.paint(std::string(stl.cross()) + " DEADLOCK at t=" + std::to_string(d.time), "1;31") << " among";
        for (Pid p : d.processes) os << ' ' << r.processes.at(static_cast<std::size_t>(p - 1)).name;
        os << "\n  circular wait:";
        for (const auto& cyc : d.cycles) {
            os << ' ';
            for (Pid p : cyc) os << r.processes.at(static_cast<std::size_t>(p - 1)).name << " -> ";
            os << r.processes.at(static_cast<std::size_t>(cyc.front() - 1)).name;
        }
        os << "\n  " << style().dim("conditions:") << " mutual exclusion " << (d.mutualExclusion ? "yes" : "no") << ", hold & wait "
           << (d.holdAndWait ? "yes" : "no") << ", no preemption " << (d.noPreemption ? "yes" : "no")
           << ", circular wait " << (d.circularWait ? "yes" : "no") << "\n  action: " << d.action;
        for (Pid v : d.victims) os << " [victim " << r.processes.at(static_cast<std::size_t>(v - 1)).name << ']';
        os << '\n';
        std::istringstream st(d.state);
        std::string line;
        while (std::getline(st, line)) os << "  " << line << '\n';
    }
    return os.str();
}

// ---- commands -------------------------------------------------------------------------

int cmdCreate(Args& a, Session& s, std::ostream& out) {
    ProcessSpec p{a.get("name", "P" + std::to_string(s.processes.size() + 1)), a.num("arrival", 0),
                  static_cast<Priority>(a.num("priority", 0)), BurstSequence::cpuOnly(1), a.num("memory", 0),
                  std::nullopt, a.get("category", "default")};
    checkToken("name", p.name);
    checkToken("category", p.category);
    for (const auto& q : s.processes) {
        if (q.name == p.name) throw std::invalid_argument("a process named '" + p.name + "' already exists");
    }
    if (const auto b = a.get("bursts")) {
        std::vector<SimTime> v;
        for (const auto& x : splitList(*b, ',')) v.push_back(std::stoll(x));
        p.bursts = BurstSequence::alternating(v);
    } else {
        p.bursts = BurstSequence::cpuOnly(a.num("burst", 10));
    }
    if (const auto aff = a.get("affinity")) {
        p.affinityMask = 0;
        for (const auto& c : splitList(*aff, ',')) {
            const int core = std::stoi(c);
            if (core < 0 || core > 63) throw std::invalid_argument("affinity cores must be 0..63");
            p.affinityMask |= std::uint64_t{1} << core;
        }
    }
    for (const auto& lock : a.all("lock")) {
        // NAME@FROM-TO[xCOUNT]
        const auto at = lock.find('@'), dash = lock.find('-', at == std::string::npos ? 0 : at);
        if (at == std::string::npos || dash == std::string::npos) {
            throw std::invalid_argument("--lock expects NAME@FROM-TO[xCOUNT], e.g. R1@2-6");
        }
        const auto x = lock.find('x', dash);
        const ResourceId r = s.resourceId(lock.substr(0, at));
        const SimTime from = std::stoll(lock.substr(at + 1, dash - at - 1));
        const SimTime to = std::stoll(lock.substr(dash + 1, x == std::string::npos ? std::string::npos : x - dash - 1));
        const auto n = static_cast<std::int32_t>(x == std::string::npos ? 1 : std::stoi(lock.substr(x + 1)));
        p.resources.push_back({K::Acquire, from, r, n});
        p.resources.push_back({K::Release, to, r, n});
    }
    std::stable_sort(p.resources.begin(), p.resources.end(),
                     [](const ResourceAction& l, const ResourceAction& r) { return l.atCpu < r.atCpu; });
    a.rejectUnknown();
    validate(p);
    out << ok(style(), "created " + style().bold(p.name) + ": arrival " + std::to_string(p.arrivalTime) +
                          ", priority " + std::to_string(p.priority) + ", bursts " + p.bursts.toString());
    s.processes.push_back(std::move(p));
    return 0;
}

int cmdGenerate(Args& a, Session& s, std::ostream& out) {
    const std::string preset = a.get("preset", "mixed");
    const auto n = static_cast<std::size_t>(a.num("count", 20));
    const auto seed = static_cast<std::uint64_t>(a.num("seed", 42));
    const bool append = a.flag("append");
    a.rejectUnknown();
    auto w = presetWorkload(preset, n, seed);
    if (!append) s.processes.clear();
    const std::size_t base = s.processes.size();
    for (std::size_t i = 0; i < w.size(); ++i) {
        if (append) w[i].name = "P" + std::to_string(base + i + 1);
        s.processes.push_back(std::move(w[i]));
    }
    out << ok(style(), std::string(append ? "added " : "generated ") + std::to_string(w.size()) +
                          " processes from preset '" + preset + "' (seed " + std::to_string(seed) + ")");
    return 0;
}

int cmdAlgorithm(Args& a, Session& s, std::ostream& out) {
    std::string spec;
    if (const auto sp = a.get("spec")) {
        spec = *sp;
    } else {
        const std::string type = a.get("type", "");
        if (type.empty()) throw std::invalid_argument("give --type (fcfs, sjf, srtf, rr, priority, mlfq, mlq) or --spec");
        spec = type;
        if (type == "rr") spec += ":" + std::to_string(a.num("quantum", 4));
        if (type == "priority") {
            if (a.flag("preemptive")) spec = "priority-p";
            if (const auto ag = a.get("aging")) spec += ":aging=" + *ag;
        }
        if (type == "mlfq") {
            spec += ":" + a.get("quanta", "4/8/16");
            if (const auto b = a.get("boost")) spec += ":boost=" + *b;
            if (const auto ag = a.get("aging")) spec += ":aging=" + *ag;
        }
    }
    a.rejectUnknown();
    const auto policy = makePolicy(spec);  // validates
    s.algorithm = spec;
    out << ok(style(), "algorithm set to " + style().bold(policy->name()));
    return 0;
}

int cmdCores(Args& a, Session& s, std::ostream& out) {
    s.cores = static_cast<int>(a.num("count", s.cores));
    if (s.cores < 1 || s.cores > 64) throw std::invalid_argument("--count must be 1..64");
    if (a.has("per-core")) s.perCore = a.flag("per-core");
    if (a.has("shared")) s.perCore = !a.flag("shared");
    if (a.has("steal")) s.steal = a.flag("steal");
    s.balance = a.num("balance", s.balance);
    a.rejectUnknown();
    out << ok(style(), "cores: " + std::to_string(s.cores) + (s.perCore ? " (per-core queues)" : " (shared ready queue)"));
    return 0;
}

int cmdConfig(Args& a, Session& s, std::ostream& out) {
    s.switchCost = a.num("switch-cost", s.switchCost);
    if (a.has("initial-switch")) s.chargeInitialDispatch = a.flag("initial-switch");
    s.memory = a.num("memory", s.memory);
    if (const auto d = a.get("deadlock")) s.deadlock = parseDeadlockHandling(*d);
    if (a.has("inheritance")) s.inheritance = a.flag("inheritance");
    s.starvation = a.num("starvation", s.starvation);
    a.rejectUnknown();
    if (s.switchCost < 0 || s.memory < 0 || s.starvation < 0) throw std::invalid_argument("values must be >= 0");
    out << settings(s);
    return 0;
}

int cmdResource(Args& a, Session& s, std::ostream& out) {
    const std::string name = a.get("name", "");
    const auto n = static_cast<std::int32_t>(a.num("instances", 1));
    a.rejectUnknown();
    checkToken("resource name", name);
    if (n < 1) throw std::invalid_argument("--instances must be >= 1");
    for (auto& [rn, rc] : s.resources) {
        if (rn == name) {
            rc = n;
            out << ok(style(), "resource " + name + " now has " + std::to_string(n) + " instance(s)");
            return 0;
        }
    }
    s.resources.emplace_back(name, n);
    out << ok(style(), "added resource " + name + " with " + std::to_string(n) + " instance(s)");
    return 0;
}

int cmdRemove(Args& a, Session& s, std::ostream& out) {
    const std::string name = a.get("name", "");
    a.rejectUnknown();
    const auto it = std::find_if(s.processes.begin(), s.processes.end(), [&](const auto& p) { return p.name == name; });
    if (it == s.processes.end()) throw std::invalid_argument("no process named '" + name + "'");
    s.processes.erase(it);
    out << ok(style(), "removed " + name);
    return 0;
}

int cmdRun(Args& a, Session& s, std::ostream& out) {
    const bool trace = a.flag("trace");
    const auto logLines = static_cast<std::size_t>(a.num("log", 40));
    const bool gantt = !a.has("no-gantt") || !a.flag("no-gantt");
    a.rejectUnknown();
    requireWorkload(s);
    const Style& st = style();
    out << section(st, "Configuration") << settings(s) << section(st, "Process table") << workloadTable(s);
    std::vector<std::string> names;
    for (const auto& p : s.processes) names.push_back(p.name);
    std::function<void(const InstantSnapshot&)> obs;
    std::ostringstream traceOut;
    if (trace) obs = [&](const InstantSnapshot& snap) { traceOut << prettyTrace(snap, names, st); };
    const auto r = simulateSession(s, s.effectivePolicy(), true, obs);
    if (trace) out << section(st, "Trace (state after each instant)") << traceOut.str();
    if (gantt) out << section(st, "Gantt chart") << prettyGantt(r, st);
    out << section(st, "Event history") << prettyLog(r, st, logLines);
    if (!r.deadlocks.empty()) out << section(st, "Deadlocks") << deadlockReport(r);
    out << section(st, "Results") << prettyResults(r, st) << section(st, "Performance report") << prettySummary(r, st);
    return 0;
}

int cmdMetrics(Args& a, Session& s, std::ostream& out) {
    a.rejectUnknown();
    requireWorkload(s);
    const auto r = simulateSession(s, s.effectivePolicy(), false);
    out << prettyResults(r, style()) << '\n' << prettySummary(r, style());
    return 0;
}

int cmdCompare(Args& a, Session& s, std::ostream& out) {
    const std::string list = a.get("policies", "");
    a.rejectUnknown();
    requireWorkload(s);
    const auto specs = list.empty() ? standardPolicySpecs() : splitList(list, ',');
    std::vector<SimulationResult> runs;
    for (const auto& spec : specs) {
        Session copy = s;
        copy.algorithm = spec;
        runs.push_back(simulateSession(copy, copy.effectivePolicy(), false));
    }
    out << section(style(), "Comparison") << "  Same workload: " << s.processes.size() << " processes, " << s.cores
        << " core(s), switch cost " << s.switchCost << "\n\n"
        << prettyComparison(runs, style());
    // Call out the winners per metric.
    auto best = [&](auto metric, bool lowIsGood) {
        std::size_t b = 0;
        for (std::size_t i = 1; i < runs.size(); ++i) {
            if (lowIsGood ? metric(runs[i]) < metric(runs[b]) : metric(runs[i]) > metric(runs[b])) b = i;
        }
        return runs[b].algorithm;
    };
    out << "\n  " << style().green(style().check()) << " Lowest average waiting time : " << best([](const auto& r) { return r.summary.avgWaiting; }, true)
        << "\n  " << style().green(style().check()) << " Lowest average response time: " << best([](const auto& r) { return r.summary.avgResponse; }, true)
        << "\n  " << style().green(style().check()) << " Fewest context switches     : "
        << best([](const auto& r) { return static_cast<double>(r.summary.contextSwitches); }, true)
        << "\n  " << style().green(style().check()) << " Fairest (Jain index)        : " << best([](const auto& r) { return r.summary.fairness; }, false) << '\n';
    return 0;
}

int cmdExport(Args& a, Session& s, std::ostream& out) {
    const std::string format = a.get("format", "csv");
    const std::string prefix = a.get("out", "schedule");
    a.rejectUnknown();
    requireWorkload(s);
    const auto r = simulateSession(s, s.effectivePolicy(), true);
    auto write = [&](const std::string& file, const std::string& content) {
        std::ofstream f(file);
        if (!f) throw std::runtime_error("cannot write " + file);
        f << content;
        out << ok(style(), "wrote " + file);
    };
    if (format == "csv") {
        write(prefix + "-processes.csv", processesCsv(r));
        write(prefix + "-gantt.csv", ganttCsv(r));
        write(prefix + "-summary.csv", comparisonCsv({r}));
        out << "plot it: python3 scripts/plot_gantt.py " << prefix << "-gantt.csv\n";
    } else if (format == "json") {
        write(prefix + ".json", resultJson(r));
    } else if (format == "html") {
        // Include every standard policy (and this run's) on the same workload.
        std::vector<SimulationResult> others;
        auto specs = standardPolicySpecs();
        if (std::find(specs.begin(), specs.end(), s.algorithm) == specs.end()) specs.insert(specs.begin(), s.algorithm);
        for (const auto& spec : specs) {
            Session copy = s;
            copy.algorithm = spec;
            others.push_back(simulateSession(copy, copy.effectivePolicy(), false));
        }
        write(prefix + ".html", htmlReport(r, others));
        out << "  open it in a browser: " << style().cyan(fs::absolute(prefix + ".html").string()) << '\n';
    } else {
        throw std::invalid_argument("--format must be csv, json or html");
    }
    return 0;
}

std::vector<ProcessSpec> crossedLocks() {
    auto p = [](std::string n, ResourceId first, ResourceId second) {
        ProcessSpec s{std::move(n), 0, 0, BurstSequence::cpuOnly(10), 0, std::nullopt, "default"};
        s.resources = {{K::Acquire, 0, first, 1}, {K::Acquire, 2, second, 1}, {K::Release, 6, 0, 1}, {K::Release, 6, 1, 1}};
        return s;
    };
    return {p("P1", 0, 1), p("P2", 1, 0)};
}

int cmdDeadlockDemo(Args& a, Session&, std::ostream& out) {
    const std::string mode = a.get("mode", "all");
    a.rejectUnknown();
    std::vector<DeadlockHandling> modes;
    if (mode == "all") {
        modes = {DeadlockHandling::Detect, DeadlockHandling::Terminate, DeadlockHandling::Preempt, DeadlockHandling::Avoid};
    } else {
        modes = {parseDeadlockHandling(mode)};
    }
    out << "Two processes on two cores lock R1 and R2 in opposite order:\n"
           "  P1: lock R1 at cpu 0, lock R2 at cpu 2, unlock both at cpu 6 (10 ticks of CPU)\n"
           "  P2: lock R2 at cpu 0, lock R1 at cpu 2, unlock both at cpu 6 (10 ticks of CPU)\n\n";
    for (auto m : modes) {
        EngineConfig c;
        c.cores = 2;
        c.resourceTypes = {{"R1", 1}, {"R2", 1}};
        c.deadlockHandling = m;
        const auto r = simulate(crossedLocks(), makePolicy("fcfs"), c);
        out << section(style(), "Deadlock handling: " + toString(m));
        if (r.deadlocks.empty()) out << "no deadlock occurred (Banker's algorithm kept every state safe)\n";
        out << deadlockReport(r) << '\n' << prettyGantt(r, style());
        for (const auto& p : r.processes) {
            out << "  " << p.name << ": "
                << (p.finished ? "finished at t=" + std::to_string(p.completion)
                               : p.killed ? std::string("killed") : std::string("blocked forever"))
                << '\n';
        }
        out << '\n';
    }
    // Banker's textbook example as a bonus.
    const std::map<Pid, ResourceVector> max{{0, {7, 5, 3}}, {1, {3, 2, 2}}, {2, {9, 0, 2}}, {3, {2, 2, 2}}, {4, {4, 3, 3}}};
    const std::map<Pid, ResourceVector> alloc{{0, {0, 1, 0}}, {1, {2, 0, 0}}, {2, {3, 0, 2}}, {3, {2, 1, 1}}, {4, {0, 0, 2}}};
    const auto safe = bankersSafety({3, 3, 2}, max, alloc);
    out << "=== Banker's algorithm, textbook state (A=10 B=5 C=7, available 3 3 2) ===\n"
        << (safe.safe ? "SAFE, sequence:" : "UNSAFE");
    for (Pid p : safe.sequence) out << " P" << p;
    out << '\n';
    return 0;
}

int cmdInversionDemo(Args& a, Session&, std::ostream& out) {
    a.rejectUnknown();
    auto p = [](std::string n, SimTime arr, SimTime cpu, Priority pr, std::vector<ResourceAction> sc) {
        ProcessSpec s{std::move(n), arr, pr, BurstSequence::cpuOnly(cpu), 0, std::nullopt, "default"};
        s.resources = std::move(sc);
        return s;
    };
    const std::vector<ProcessSpec> w{p("L", 0, 6, 5, {{K::Acquire, 1, 0, 1}, {K::Release, 5, 0, 1}}),
                                     p("H", 2, 3, 1, {{K::Acquire, 1, 0, 1}, {K::Release, 2, 0, 1}}),
                                     p("M", 3, 6, 3, {})};
    out << "Preemptive priority (lower number = more important):\n"
           "  L (prio 5) locks R at cpu 1..5;  H (prio 1, arrives t=2) needs R;  M (prio 3, arrives t=3) is CPU-bound\n";
    for (bool inherit : {false, true}) {
        EngineConfig c;
        c.resourceTypes = {{"R", 1}};
        c.priorityInheritance = inherit;
        const auto r = simulate(w, makePolicy("priority-p"), c);
        out << section(style(), inherit ? "WITH priority inheritance" : "WITHOUT priority inheritance (priority inversion)")
            << prettyGantt(r, style());
        for (const auto& pr : r.processes) {
            if (pr.name == "H") out << "H completes at t=" << pr.completion << '\n';
        }
    }
    return 0;
}

int cmdConcurrent(Args& a, Session& s, std::ostream& out) {
    const int threads = static_cast<int>(a.num("threads", s.cores));
    const SimTime q = a.num("quantum", 4);
    a.rejectUnknown();
    requireWorkload(s);
    for (const auto& p : s.processes) {
        if (!p.resources.empty()) throw std::invalid_argument("concurrent mode does not model resources");
    }
    ConcurrentExecutor ex(ConcurrentExecutor::Config{threads, q, 100'000'000});
    for (const auto& p : s.processes) ex.addProcess(p);
    const auto r = ex.run();
    out << "Ran with " << threads << " worker threads (one per simulated core), round robin q=" << q
        << ".\nThe host OS decides which thread picks up which process, so this schedule can differ between runs.\n\n"
        << prettyGantt(r, style()) << '\n'
        << prettySummary(r, style());
    return 0;
}

}  // namespace

void setStyle(const Style& s) { globalStyle() = s; }

void printHelp(std::ostream& out) {
    out << R"(scheduler - OS process scheduling simulator

Workload (saved in the session file between commands):
  create   --name P1 --arrival 0 --burst 10 --priority 2
           [--bursts 5,4,3]          CPU,IO,CPU,... instead of --burst
           [--category batch] [--memory KB] [--affinity 0,1] [--lock R1@2-6[x2]]
  generate --preset mixed --count 20 --seed 42 [--append]
           presets: textbook cpu-bound io-bound mixed convoy multilevel
  remove   --name P1
  resource --name R1 --instances 1
  list                                show the workload and settings
  reset                               delete the session

Settings:
  algorithm --type fcfs|sjf|srtf|rr|priority|mlfq|mlq
            [--quantum 4] [--preemptive] [--aging 20] [--quanta 4/8/16] [--boost 200]
            or --spec rr:4 | priority-p:aging=20 | mlfq:2/4:boost=50 ...
  cores     --count 4 [--per-core] [--steal] [--balance 10] [--shared]
  config    [--switch-cost 1] [--initial-switch on|off] [--memory KB]
            [--deadlock detect|terminate|preempt|avoid] [--inheritance on|off] [--starvation 100]

Run and analyse:
  run      [--trace] [--log 40] [--no-gantt]   process table, Gantt, events, report
  metrics                              performance report only
  compare  [--policies fcfs,sjf,rr:4]  every policy on the same workload
  export   --format csv|json|html [--out schedule]   html = interactive report for the browser
  concurrent [--threads 4] [--quantum 4]   real worker threads (non-deterministic)

Demos:
  deadlock-demo [--mode all|detect|terminate|preempt|avoid]
  inversion-demo

Global options: --session FILE (default ./scheduler-session.txt or $SCHEDULER_SESSION)
                --color auto|always|never   --plain (no colors, ASCII only; NO_COLOR is honoured)
)";
}

int runCommand(const std::string& command, Args& args, const std::filesystem::path& sessionFile, std::ostream& out) {
    using Handler = int (*)(Args&, Session&, std::ostream&);
    static const std::map<std::string, std::pair<Handler, bool>> table{
        // name -> handler, modifies session
        {"create", {cmdCreate, true}},       {"generate", {cmdGenerate, true}},   {"algorithm", {cmdAlgorithm, true}},
        {"cores", {cmdCores, true}},         {"config", {cmdConfig, true}},       {"resource", {cmdResource, true}},
        {"remove", {cmdRemove, true}},       {"run", {cmdRun, false}},            {"metrics", {cmdMetrics, false}},
        {"compare", {cmdCompare, false}},    {"export", {cmdExport, false}},      {"concurrent", {cmdConcurrent, false}},
        {"deadlock-demo", {cmdDeadlockDemo, false}}, {"inversion-demo", {cmdInversionDemo, false}},
    };
    if (command == "help" || command == "--help" || command == "-h") {
        printHelp(out);
        return 0;
    }
    if (command == "reset") {
        args.rejectUnknown();
        std::filesystem::remove(sessionFile);
        out << ok(style(), "session cleared");
        return 0;
    }
    if (command == "list" || command == "status") {
        args.rejectUnknown();
        const Session s = Session::load(sessionFile);
        out << section(style(), "Settings") << settings(s) << section(style(), "Workload")
            << (s.processes.empty() ? style().dim("  (no processes yet: try 'scheduler generate --preset mixed')\n")
                                    : workloadTable(s));
        return 0;
    }
    const auto it = table.find(command);
    if (it == table.end()) throw std::invalid_argument("unknown command '" + command + "' (try: scheduler help)");
    Session s = Session::load(sessionFile);
    const int rc = it->second.first(args, s, out);
    if (it->second.second && rc == 0) s.save(sessionFile);
    return rc;
}

}  // namespace sched::cli
