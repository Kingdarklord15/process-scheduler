// Benchmark suite. Every number it prints or writes comes from actually
// running the simulator on the host; nothing is estimated.
//
//   run_benchmarks [output-dir] [--quick]
//
// Writes:
//   scaling.csv       every standard policy on the "mixed" workload at
//                     10 / 100 / 1,000 / 10,000 processes (1 core, switch cost 1)
//   presets.csv       every policy on every preset workload (100 processes)
//   quantum_sweep.csv Round Robin quantum x switch cost -> utilization, throughput
//   cores.csv         1/2/4/8 cores, shared vs per-core (+stealing) queues

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <string>

#include "events/simulation_engine.hpp"
#include "metrics/report.hpp"
#include "scheduler/policy_factory.hpp"
#include "workload/workload_generator.hpp"

using namespace sched;
namespace fs = std::filesystem;

namespace {

struct Timed {
    SimulationResult result;
    double millis;
};

std::string pad(const std::string& s, std::size_t w) {
    return s.size() + 1 >= w ? s.substr(0, w - 2) + "~ " : s + std::string(w - s.size(), ' ');
}

Timed timedRun(const std::vector<ProcessSpec>& w, const std::string& policy, EngineConfig cfg) {
    cfg.recordLog = false;
    const auto start = std::chrono::steady_clock::now();
    auto r = simulate(w, makePolicy(policy), cfg);
    const auto end = std::chrono::steady_clock::now();
    return {std::move(r), std::chrono::duration<double, std::milli>(end - start).count()};
}

std::string row(const std::string& workload, std::size_t n, const std::string& spec, const Timed& t, int cores,
                SimTime cost) {
    const Summary& s = t.result.summary;
    std::ostringstream os;
    os << std::fixed << std::setprecision(4) << workload << ',' << n << ",\"" << spec << "\",\"" << t.result.algorithm
       << "\"," << cores << ',' << cost << ',' << t.millis << ',' << s.makespan << ',' << s.avgWaiting << ','
       << s.avgTurnaround << ',' << s.avgResponse << ',' << s.cpuUtilization << ',' << s.switchOverheadPct << ','
       << s.throughput << ',' << s.contextSwitches << ',' << s.preemptions << ',' << s.migrations << ','
       << s.maxWaiting << ',' << s.starved << ',' << s.fairness << '\n';
    return os.str();
}

const char* kHeader =
    "workload,processes,policy_spec,algorithm,cores,switch_cost,sim_ms,makespan,avg_waiting,avg_turnaround,"
    "avg_response,cpu_utilization,switch_overhead_pct,throughput,context_switches,preemptions,migrations,"
    "max_waiting,starved,fairness\n";

}  // namespace

int main(int argc, char** argv) {
    fs::path out = "benchmark-results";
    bool quick = false;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--quick") {
            quick = true;
        } else {
            out = a;
        }
    }
    fs::create_directories(out);
    const std::uint64_t seed = 2026;
    const auto policies = standardPolicySpecs();

    // 1. Scaling ---------------------------------------------------------------
    {
        std::ofstream csv(out / "scaling.csv");
        csv << kHeader;
        const std::vector<std::size_t> sizes = quick ? std::vector<std::size_t>{10, 100, 1000}
                                                     : std::vector<std::size_t>{10, 100, 1000, 10000};
        for (std::size_t n : sizes) {
            const auto w = presetWorkload("mixed", n, seed);
            std::cout << "\n== mixed workload, " << n << " processes, 1 core, switch cost 1 ==\n"
                      << std::left << std::setw(34) << "policy" << std::setw(11) << "sim ms" << std::setw(10)
                      << "AvgWait" << std::setw(10) << "AvgTAT" << std::setw(9) << "AvgResp" << std::setw(8) << "CPU%"
                      << std::setw(9) << "CS" << std::setw(9) << "MaxWait" << "Starved\n";
            for (const auto& p : policies) {
                EngineConfig cfg;
                cfg.contextSwitchCost = 1;
                cfg.starvationThreshold = 1000;
                const Timed t = timedRun(w, p, cfg);
                csv << row("mixed", n, p, t, 1, 1);
                const Summary& s = t.result.summary;
                std::cout << std::left << std::fixed << std::setprecision(2) << pad(t.result.algorithm, 34)
                          << std::setw(11) << t.millis << std::setw(10) << s.avgWaiting << std::setw(10)
                          << s.avgTurnaround << std::setw(9) << s.avgResponse << std::setw(8) << s.cpuUtilization
                          << std::setw(9) << s.contextSwitches << std::setw(9) << s.maxWaiting << s.starved << '\n';
            }
        }
    }

    // 2. Presets ---------------------------------------------------------------
    {
        std::ofstream csv(out / "presets.csv");
        csv << kHeader;
        for (const auto& preset : presetNames()) {
            const auto w = presetWorkload(preset, 100, seed);
            for (const auto& p : policies) {
                EngineConfig cfg;
                cfg.contextSwitchCost = 1;
                cfg.starvationThreshold = 1000;
                csv << row(preset, w.size(), p, timedRun(w, p, cfg), 1, 1);
            }
        }
    }

    // 3. Quantum sweep -----------------------------------------------------------
    {
        std::ofstream csv(out / "quantum_sweep.csv");
        csv << kHeader;
        const auto w = presetWorkload("cpu-bound", quick ? 100 : 500, seed);
        std::cout << "\n== Round Robin quantum vs context-switch cost (cpu-bound, " << w.size() << " processes) ==\n"
                  << "quantum  cost  CPU%     overhead%  throughput  switches  avg response\n";
        for (SimTime cost : {0, 1, 2, 5}) {
            for (SimTime q : {1, 2, 4, 8, 16, 32, 64}) {
                EngineConfig cfg;
                cfg.contextSwitchCost = cost;
                const std::string spec = "rr:" + std::to_string(q);
                const Timed t = timedRun(w, spec, cfg);
                csv << row("cpu-bound", w.size(), spec, t, 1, cost);
                const Summary& s = t.result.summary;
                std::cout << std::left << std::fixed << std::setprecision(2) << std::setw(9) << q << std::setw(6)
                          << cost << std::setw(9) << s.cpuUtilization << std::setw(11) << s.switchOverheadPct
                          << std::setw(12) << std::setprecision(5) << s.throughput << std::setw(10)
                          << s.contextSwitches << std::setprecision(2) << s.avgResponse << '\n';
            }
        }
    }

    // 4. Cores and queue topology ---------------------------------------------------
    {
        std::ofstream csv(out / "cores.csv");
        csv << kHeader;
        // Arrivals compressed 6x: offered load ~5 on one core, ~0.65 on eight,
        // so the number of cores actually matters.
        auto w = presetWorkload("mixed", quick ? 300 : 2000, seed);
        for (auto& p : w) p.arrivalTime /= 6;
        std::cout << "\n== cores and ready-queue topology (mixed with 6x arrival rate, " << w.size()
                  << " processes, RR q=8) ==\n"
                  << "cores  topology            makespan  CPU%    AvgWait   migrations\n";
        for (int cores : {1, 2, 4, 8}) {
            for (const std::string topo : {"shared", "per-core", "per-core+steal"}) {
                if (cores == 1 && topo != "shared") continue;
                std::string spec = "rr:8";
                if (topo == "per-core") spec = "percore:" + std::to_string(cores) + ":rr:8";
                if (topo == "per-core+steal") spec = "percore:" + std::to_string(cores) + ":rr:8:steal";
                EngineConfig cfg;
                cfg.cores = cores;
                cfg.contextSwitchCost = 1;
                const Timed t = timedRun(w, spec, cfg);
                csv << row(topo, w.size(), spec, t, cores, 1);
                const Summary& s = t.result.summary;
                std::cout << std::left << std::fixed << std::setprecision(2) << std::setw(7) << cores
                          << std::setw(20) << topo << std::setw(10) << s.makespan << std::setw(8) << s.cpuUtilization
                          << std::setw(10) << s.avgWaiting << s.migrations << '\n';
            }
        }
    }
    std::cout << "\nCSV files written to " << fs::absolute(out) << '\n';
    return 0;
}
