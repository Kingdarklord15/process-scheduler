// Runs one workload (CPU + I/O bursts) through every Phase 2 policy on the
// same engine and prints a Gantt chart per policy plus a comparison table.

#include <iostream>
#include <memory>
#include <vector>

#include "events/simulation_engine.hpp"
#include "metrics/report.hpp"
#include "scheduler/fcfs.hpp"
#include "scheduler/mlfq.hpp"
#include "scheduler/multilevel_queue.hpp"
#include "scheduler/priority.hpp"
#include "scheduler/round_robin.hpp"
#include "scheduler/shortest_job.hpp"

using namespace sched;

namespace {
ProcessSpec p(std::string name, SimTime arrival, std::vector<SimTime> bursts, Priority prio,
              std::string category = "default") {
    return ProcessSpec{std::move(name), arrival, prio, BurstSequence::alternating(bursts), 0, std::nullopt,
                       std::move(category)};
}
}  // namespace

int main(int argc, char** argv) {
    const SimTime cost = argc > 1 ? std::stoll(argv[1]) : 1;
    const std::vector<ProcessSpec> workload{
        p("P1", 0, {5, 4, 3}, 3), p("P2", 0, {7, 2, 4}, 1), p("P3", 2, {2}, 4, "high"),
        p("P4", 3, {6, 3, 2}, 2), p("P5", 6, {1, 1, 1}, 5, "high"),
    };
    EngineConfig cfg;
    cfg.contextSwitchCost = cost;

    std::vector<std::unique_ptr<IScheduler>> policies;
    policies.push_back(std::make_unique<FcfsScheduler>());
    policies.push_back(std::make_unique<ShortestJobScheduler>(false));
    policies.push_back(std::make_unique<ShortestJobScheduler>(true));
    policies.push_back(std::make_unique<RoundRobinScheduler>(3));
    policies.push_back(std::make_unique<PriorityScheduler>(PriorityScheduler::Config{}));
    PriorityScheduler::Config pre;
    pre.preemptive = true;
    policies.push_back(std::make_unique<PriorityScheduler>(pre));
    policies.push_back(std::make_unique<MlfqScheduler>(MlfqScheduler::Config{{2, 4}, true, 20, 10}));
    std::vector<MultilevelQueueScheduler::Queue> queues;
    queues.push_back({"high", {"high"}, std::make_unique<RoundRobinScheduler>(2)});
    queues.push_back({"low", {"default"}, std::make_unique<FcfsScheduler>()});
    policies.push_back(std::make_unique<MultilevelQueueScheduler>(std::move(queues),
                                                                  MultilevelQueueScheduler::Config{}));

    std::vector<SimulationResult> runs;
    for (auto& pol : policies) {
        runs.push_back(simulate(workload, std::move(pol), cfg));
        const auto& r = runs.back();
        std::cout << "=== " << r.algorithm << " ===\n" << renderGantt(r) << renderGanttList(r) << '\n';
    }
    std::cout << "Context switch cost = " << cost << "\n\n" << renderComparison(runs);
    return 0;
}
