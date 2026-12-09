// Phases 8-9 demo: two processes lock two resources in opposite order, run
// under each deadlock-handling strategy; then priority inversion with and
// without priority inheritance.

#include <iostream>
#include <memory>

#include "events/simulation_engine.hpp"
#include "metrics/report.hpp"
#include "resources/deadlock.hpp"
#include "scheduler/fcfs.hpp"
#include "scheduler/priority.hpp"

using namespace sched;
using K = ResourceAction::Kind;

namespace {

ProcessSpec p(std::string name, SimTime arrival, SimTime cpu, Priority prio, std::vector<ResourceAction> script) {
    ProcessSpec s{std::move(name), arrival, prio, BurstSequence::cpuOnly(cpu), 0, std::nullopt, "default"};
    s.resources = std::move(script);
    return s;
}

const char* name(DeadlockHandling h) {
    switch (h) {
        case DeadlockHandling::Detect: return "Detect (stop and report)";
        case DeadlockHandling::Terminate: return "Recover by terminating a victim";
        case DeadlockHandling::Preempt: return "Recover by preempting resources";
        case DeadlockHandling::Avoid: return "Avoid with Banker's algorithm";
    }
    return "?";
}

}  // namespace

int main() {
    const std::vector<ProcessSpec> crossed{
        p("P1", 0, 10, 0, {{K::Acquire, 0, 0}, {K::Acquire, 2, 1}, {K::Release, 6, 0}, {K::Release, 6, 1}}),
        p("P2", 0, 10, 0, {{K::Acquire, 0, 1}, {K::Acquire, 2, 0}, {K::Release, 6, 0}, {K::Release, 6, 1}}),
    };
    for (auto h : {DeadlockHandling::Detect, DeadlockHandling::Terminate, DeadlockHandling::Preempt,
                   DeadlockHandling::Avoid}) {
        EngineConfig c;
        c.cores = 2;
        c.resourceTypes = {{"R1", 1}, {"R2", 1}};
        c.deadlockHandling = h;
        const auto r = simulate(crossed, std::make_unique<FcfsScheduler>(), c);
        std::cout << "=== " << name(h) << " ===\n";
        for (const auto& d : r.deadlocks) {
            std::cout << "Deadlock at t=" << d.time << " among";
            for (Pid x : d.processes) std::cout << " P" << x;
            std::cout << "; circular wait:";
            for (const auto& cyc : d.cycles) {
                for (Pid x : cyc) std::cout << " P" << x << " ->";
                std::cout << " P" << cyc.front();
            }
            std::cout << "\nConditions: mutual exclusion=" << d.mutualExclusion << " hold&wait=" << d.holdAndWait
                      << " no preemption=" << d.noPreemption << " circular wait=" << d.circularWait
                      << "\nAction: " << d.action;
            for (Pid v : d.victims) std::cout << " (victim P" << v << ")";
            std::cout << '\n' << d.state;
        }
        if (r.deadlocks.empty()) std::cout << "No deadlock occurred.\n";
        std::cout << renderGanttList(r);
        for (const auto& pr : r.processes) {
            std::cout << pr.name << ": " << (pr.finished ? "finished at " + std::to_string(pr.completion)
                                                         : pr.killed ? std::string("killed") : std::string("stuck"))
                      << '\n';
        }
        std::cout << '\n';
    }

    std::cout << "=== Priority inversion (preemptive priority, lower number = more important) ===\n"
                 "L(prio 5) locks R; H(prio 1) needs R; M(prio 3) is CPU-bound\n";
    const std::vector<ProcessSpec> inv{p("L", 0, 6, 5, {{K::Acquire, 1, 0}, {K::Release, 5, 0}}),
                                       p("H", 2, 3, 1, {{K::Acquire, 1, 0}, {K::Release, 2, 0}}),
                                       p("M", 3, 6, 3, {})};
    for (bool inherit : {false, true}) {
        EngineConfig c;
        c.resourceTypes = {{"R", 1}};
        c.priorityInheritance = inherit;
        PriorityScheduler::Config pc;
        pc.preemptive = true;
        const auto r = simulate(inv, std::make_unique<PriorityScheduler>(pc), c);
        std::cout << (inherit ? "\nWith priority inheritance:\n" : "\nWithout priority inheritance:\n")
                  << renderGantt(r) << renderGanttList(r);
        for (const auto& pr : r.processes) {
            if (pr.name == "H") std::cout << "H finishes at t=" << pr.completion << '\n';
        }
    }
    return 0;
}
