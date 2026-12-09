#include "commands.hpp"

#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <map>
#include <sstream>

#include "cpu/concurrent_executor.hpp"
#include "metrics/report.hpp"
#include "resources/deadlock.hpp"
#include "scheduler/policy_factory.hpp"
#include "session.hpp"
#include "workload/workload_generator.hpp"

namespace sched::cli {

namespace {

using K = ResourceAction::Kind;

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
    std::ostringstream os;
    os << std::left << std::setw(5) << "PID" << std::setw(10) << "Name" << std::setw(8) << "Arrive" << std::setw(6)
       << "Prio" << std::setw(13) << "Category" << std::setw(22) << "Bursts" << "Resources\n";
    Pid pid = 1;
    for (const auto& p : s.processes) {
        std::string res;
        for (const auto& a : p.resources) {
            res += std::string(a.kind == K::Acquire ? "+" : "-") + s.resources.at(static_cast<std::size_t>(a.resource)).first +
                   "@" + std::to_string(a.atCpu) + " ";
        }
        os << std::left << std::setw(5) << pid++ << std::setw(10) << p.name << std::setw(8) << p.arrivalTime
           << std::setw(6) << p.priority << std::setw(13) << p.category << std::setw(22) << p.bursts.toString()
           << (res.empty() ? "-" : res) << '\n';
    }
    return os.str();
}

std::string settings(const Session& s) {
    std::ostringstream os;
    os << "Algorithm        : " << s.algorithm << " (" << makePolicy(s.effectivePolicy())->name() << ")\n"
       << "Cores            : " << s.cores
       << (s.perCore ? std::string(" with per-core queues") + (s.steal ? ", work stealing" : "") +
                           (s.balance ? ", balancing every " + std::to_string(s.balance) : "")
                     : std::string(" sharing one ready queue"))
       << "\nContext switch   : " << s.switchCost << " tick(s)" << (s.chargeInitialDispatch ? "" : ", first load free")
       << "\nMemory           : " << (s.memory ? std::to_string(s.memory) + " KB" : std::string("unlimited"))
       << "\nResources        : ";
    if (s.resources.empty()) os << "none";
    for (const auto& [n, c] : s.resources) os << n << "(" << c << ") ";
    os << "\nDeadlocks        : " << toString(s.deadlock) << "\nPriority inherit.: " << (s.inheritance ? "on" : "off")
       << "\nStarvation limit : " << (s.starvation ? std::to_string(s.starvation) : std::string("off"))
       << "\nProcesses        : " << s.processes.size() << '\n';
    return os.str();
}

std::string deadlockReport(const SimulationResult& r) {
    std::ostringstream os;
    for (const auto& d : r.deadlocks) {
        os << "DEADLOCK at t=" << d.time << " among";
        for (Pid p : d.processes) os << ' ' << r.processes.at(static_cast<std::size_t>(p - 1)).name;
        os << "\n  circular wait:";
        for (const auto& cyc : d.cycles) {
            os << ' ';
            for (Pid p : cyc) os << r.processes.at(static_cast<std::size_t>(p - 1)).name << " -> ";
            os << r.processes.at(static_cast<std::size_t>(cyc.front() - 1)).name;
        }
        os << "\n  conditions: mutual exclusion " << (d.mutualExclusion ? "yes" : "no") << ", hold & wait "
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
    out << "created " << p.name << ": arrival " << p.arrivalTime << ", priority " << p.priority << ", bursts "
        << p.bursts.toString() << '\n';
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
    out << (append ? "added " : "generated ") << w.size() << " processes from preset '" << preset << "' (seed " << seed
        << ")\n";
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
    out << "algorithm set to " << policy->name() << '\n';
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
    out << "cores: " << s.cores << (s.perCore ? " (per-core queues)" : " (shared ready queue)") << '\n';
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
            out << "resource " << name << " now has " << n << " instance(s)\n";
            return 0;
        }
    }
    s.resources.emplace_back(name, n);
    out << "added resource " << name << " with " << n << " instance(s)\n";
    return 0;
}

int cmdRemove(Args& a, Session& s, std::ostream& out) {
    const std::string name = a.get("name", "");
    a.rejectUnknown();
    const auto it = std::find_if(s.processes.begin(), s.processes.end(), [&](const auto& p) { return p.name == name; });
    if (it == s.processes.end()) throw std::invalid_argument("no process named '" + name + "'");
    s.processes.erase(it);
    out << "removed " << name << '\n';
    return 0;
}

std::string traceLine(const InstantSnapshot& snap, const SimulationResult* names, const Session& s) {
    (void)names;
    auto nm = [&](Pid p) { return s.processes.at(static_cast<std::size_t>(p - 1)).name; };
    std::ostringstream os;
    os << "t=" << std::left << std::setw(6) << snap.time;
    for (const auto& c : snap.cores) {
        os << "core" << c.id << ":" << std::setw(12)
           << (c.pid ? nm(*c.pid) + (std::string(c.mode) == "switching" ? "(cs)" : "") : std::string("idle")) << ' ';
    }
    os << "ready:[";
    for (std::size_t i = 0; i < snap.readyQueue.size(); ++i) os << (i ? " " : "") << nm(snap.readyQueue[i]);
    os << "] waiting:[";
    bool first = true;
    for (const auto& [pid, st] : snap.states) {
        if (st == ProcessState::Waiting) {
            os << (first ? "" : " ") << nm(pid);
            first = false;
        }
    }
    os << "] done:";
    int done = 0;
    for (const auto& [pid, st] : snap.states) done += st == ProcessState::Terminated;
    os << done << '/' << snap.states.size() << '\n';
    return os.str();
}

int cmdRun(Args& a, Session& s, std::ostream& out) {
    const bool trace = a.flag("trace");
    const auto logLines = static_cast<std::size_t>(a.num("log", 40));
    const bool gantt = !a.has("no-gantt") || !a.flag("no-gantt");
    a.rejectUnknown();
    requireWorkload(s);
    out << "== Configuration ==\n" << settings(s) << "\n== Process table ==\n" << workloadTable(s) << '\n';
    std::function<void(const InstantSnapshot&)> obs;
    std::ostringstream traceOut;
    if (trace) obs = [&](const InstantSnapshot& snap) { traceOut << traceLine(snap, nullptr, s); };
    const auto r = simulateSession(s, s.effectivePolicy(), true, obs);
    if (trace) out << "== Trace (state after each instant) ==\n" << traceOut.str() << '\n';
    if (gantt) out << "== Gantt chart ==\n" << renderGantt(r) << renderGanttList(r) << '\n';
    out << "== Event history ==\n" << renderLog(r, logLines) << '\n';
    if (!r.deadlocks.empty()) out << "== Deadlocks ==\n" << deadlockReport(r) << '\n';
    out << "== Results ==\n" << renderProcessTable(r) << '\n' << "== Performance report ==\n" << renderSummary(r);
    return 0;
}

int cmdMetrics(Args& a, Session& s, std::ostream& out) {
    a.rejectUnknown();
    requireWorkload(s);
    const auto r = simulateSession(s, s.effectivePolicy(), false);
    out << renderProcessTable(r) << '\n' << renderSummary(r);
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
    out << "Same workload (" << s.processes.size() << " processes), " << s.cores << " core(s), switch cost "
        << s.switchCost << ":\n\n"
        << renderComparison(runs);
    // Call out the winners per metric.
    auto best = [&](auto metric, bool lowIsGood) {
        std::size_t b = 0;
        for (std::size_t i = 1; i < runs.size(); ++i) {
            if (lowIsGood ? metric(runs[i]) < metric(runs[b]) : metric(runs[i]) > metric(runs[b])) b = i;
        }
        return runs[b].algorithm;
    };
    out << "\nLowest average waiting time : " << best([](const auto& r) { return r.summary.avgWaiting; }, true)
        << "\nLowest average response time: " << best([](const auto& r) { return r.summary.avgResponse; }, true)
        << "\nFewest context switches     : "
        << best([](const auto& r) { return static_cast<double>(r.summary.contextSwitches); }, true)
        << "\nFairest (Jain index)        : " << best([](const auto& r) { return r.summary.fairness; }, false) << '\n';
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
        out << "wrote " << file << '\n';
    };
    if (format == "csv") {
        write(prefix + "-processes.csv", processesCsv(r));
        write(prefix + "-gantt.csv", ganttCsv(r));
        write(prefix + "-summary.csv", comparisonCsv({r}));
        out << "plot it: python3 scripts/plot_gantt.py " << prefix << "-gantt.csv\n";
    } else if (format == "json") {
        write(prefix + ".json", resultJson(r));
    } else {
        throw std::invalid_argument("--format must be csv or json");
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
        out << "=== deadlock handling: " << toString(m) << " ===\n";
        if (r.deadlocks.empty()) out << "no deadlock occurred (Banker's algorithm kept every state safe)\n";
        out << deadlockReport(r) << renderGanttList(r);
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
        out << '\n' << (inherit ? "WITH priority inheritance" : "WITHOUT priority inheritance (priority inversion)")
            << ":\n" << renderGantt(r) << renderGanttList(r);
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
        << renderGanttList(r) << '\n'
        << renderSummary(r);
    return 0;
}

}  // namespace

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
  export   --format csv|json [--out schedule]
  concurrent [--threads 4] [--quantum 4]   real worker threads (non-deterministic)

Demos:
  deadlock-demo [--mode all|detect|terminate|preempt|avoid]
  inversion-demo

Global option: --session FILE (default: ./scheduler-session.txt or $SCHEDULER_SESSION)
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
        out << "session cleared\n";
        return 0;
    }
    if (command == "list" || command == "status") {
        args.rejectUnknown();
        const Session s = Session::load(sessionFile);
        out << settings(s) << '\n' << (s.processes.empty() ? "(no processes)\n" : workloadTable(s));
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
