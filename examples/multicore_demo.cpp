// Phase 7 demo: the same workload on 1 core vs 4 cores with a shared queue,
// per-core queues, work stealing and load balancing, plus one run of the
// genuinely concurrent (threaded) mode.

#include <iostream>
#include <memory>

#include "cpu/concurrent_executor.hpp"
#include "events/simulation_engine.hpp"
#include "metrics/report.hpp"
#include "scheduler/per_core.hpp"
#include "scheduler/round_robin.hpp"

using namespace sched;

int main() {
    // 40 processes with mixed CPU/I-O behaviour, fixed seed.
    std::vector<ProcessSpec> w;
    unsigned x = 12345;
    auto rnd = [&](unsigned m) { x = x * 1103515245u + 12345u; return static_cast<SimTime>((x >> 16) % m); };
    for (int i = 0; i < 40; ++i) {
        std::vector<SimTime> b{1 + rnd(12)};
        for (int k = 0, n = static_cast<int>(rnd(3)); k < n; ++k) {
            b.push_back(1 + rnd(8));
            b.push_back(1 + rnd(12));
        }
        w.push_back(ProcessSpec{"P" + std::to_string(i + 1), rnd(30), 0, BurstSequence::alternating(b), 0,
                                std::nullopt, "default"});
    }
    auto rr = [] { return std::make_unique<RoundRobinScheduler>(4); };

    std::vector<SimulationResult> runs;
    EngineConfig one;
    one.contextSwitchCost = 1;
    runs.push_back(simulate(w, rr(), one));
    runs.back().algorithm = "1 core, RR(q=4)";

    EngineConfig four = one;
    four.cores = 4;
    runs.push_back(simulate(w, rr(), four));
    runs.back().algorithm = "4 cores, shared queue";
    runs.push_back(simulate(w, std::make_unique<PerCoreScheduler>(PerCoreScheduler::Config{4, false, 0}, rr), four));
    runs.back().algorithm = "4 cores, per-core queues";
    runs.push_back(simulate(w, std::make_unique<PerCoreScheduler>(PerCoreScheduler::Config{4, true, 0}, rr), four));
    runs.back().algorithm = "4 cores, per-core + stealing";
    runs.push_back(simulate(w, std::make_unique<PerCoreScheduler>(PerCoreScheduler::Config{4, false, 5}, rr), four));
    runs.back().algorithm = "4 cores, per-core + balancing";

    std::cout << renderComparison(runs) << '\n';
    for (const auto& r : runs) {
        std::cout << r.algorithm << ": makespan " << r.summary.makespan << ", migrations "
                  << r.summary.migrations << ", per-core utilization";
        for (const auto& c : r.coreStats) std::cout << ' ' << static_cast<int>(c.utilization) << '%';
        std::cout << '\n';
    }

    ConcurrentExecutor ex(ConcurrentExecutor::Config{4, 4, 1'000'000});
    for (const auto& s : w) ex.addProcess(s);
    const auto conc = ex.run();
    std::cout << "\nConcurrent mode (4 worker threads, no switch cost): makespan " << conc.summary.makespan
              << ", avg waiting " << conc.summary.avgWaiting
              << " (varies run to run: the host OS decides which thread grabs which process)\n";
    return 0;
}
