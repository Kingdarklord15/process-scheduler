// Engine behaviour: I/O bursts, context-switch accounting, multi-core
// dispatch, same-instant ordering and invariants on random workloads.

#include <gtest/gtest.h>

#include <algorithm>
#include <map>

#include "scheduler/fcfs.hpp"
#include "scheduler/priority.hpp"
#include "scheduler/round_robin.hpp"
#include "scheduler/shortest_job.hpp"
#include "test_util.hpp"

using namespace sched;
using namespace sched::test;

TEST(EventQueue, OrdersByTimeThenInsertion) {
    EventQueue q;
    q.push(5, EventKind::Arrival, 1);
    q.push(3, EventKind::Arrival, 2);
    q.push(5, EventKind::IoCompletion, 3);
    q.push(3, EventKind::CoreWakeup, 4);
    std::vector<Pid> order;
    while (!q.empty()) order.push_back(q.pop().pid);
    EXPECT_EQ(order, (std::vector<Pid>{2, 4, 1, 3}));
}

TEST(EngineIo, SpecExampleTwoProcessesWithIo) {
    // P1: CPU5 IO4 CPU3, P2: CPU7 IO2 CPU4, both at 0, FCFS, no switch cost.
    // P1 0-5 (I/O 5-9), P2 5-12 (I/O 12-14), P1 12-15 exits, P2 15-19 exits.
    EngineConfig c;
    const auto r = simulate({proc("P1", 0, {5, 4, 3}), proc("P2", 0, {7, 2, 4})},
                            std::make_unique<FcfsScheduler>(), c);
    EXPECT_EQ(runSlices(r), (std::vector<Slice>{{"P1", 0, 5}, {"P2", 5, 12}, {"P1", 12, 15}, {"P2", 15, 19}}));
    const auto& p1 = byName(r, "P1");
    const auto& p2 = byName(r, "P2");
    EXPECT_EQ(p1.completion, 15);
    EXPECT_EQ(p1.waiting, 3);   // 15 - 8 - 4  (ready 9..12)
    EXPECT_EQ(p2.completion, 19);
    EXPECT_EQ(p2.waiting, 6);   // 19 - 11 - 2 (ready 0..5 and 14..15)
    EXPECT_EQ(r.summary.makespan, 19);
    EXPECT_DOUBLE_EQ(r.summary.cpuUtilization, 100.0);
    // Block / IO_DONE events are in the history
    int blocks = 0, ioDone = 0;
    for (const auto& e : r.log) {
        blocks += e.kind == LogEntry::Kind::Block;
        ioDone += e.kind == LogEntry::Kind::IoComplete;
    }
    EXPECT_EQ(blocks, 2);
    EXPECT_EQ(ioDone, 2);
}

TEST(EngineIo, CpuIdlesWhileEveryoneDoesIo) {
    // A: CPU2 IO5 CPU1 alone -> runs 0-2, idle 2-7, runs 7-8
    const auto r = simulate({proc("A", 0, {2, 5, 1})}, std::make_unique<FcfsScheduler>());
    EXPECT_EQ(runSlices(r), (std::vector<Slice>{{"A", 0, 2}, {"A", 7, 8}}));
    EXPECT_EQ(r.coreStats[0].idle, 5);
    EXPECT_EQ(byName(r, "A").contextSwitches, 1u);  // same context resumes: no second switch
}

TEST(EngineIo, IoCompletionQueuedBeforeArrivalAtSameInstant) {
    // A: CPU1 IO2 CPU1 (back at t=3); B arrives at t=3; C runs 1-5 meanwhile.
    // At t=3 A (I/O done) enters the FCFS queue before B (arrival).
    const auto r = simulate({proc("A", 0, {1, 2, 1}), proc("C", 0, {4}), proc("B", 3, {1})},
                            std::make_unique<FcfsScheduler>());
    EXPECT_EQ(runSlices(r), (std::vector<Slice>{{"A", 0, 1}, {"C", 1, 5}, {"A", 5, 6}, {"B", 6, 7}}));
}

TEST(ContextSwitch, CostIsChargedAndSeparatedFromIdle) {
    // FCFS, cost 1: cs 0-1, P1 1-4, cs 4-5, P2 5-8
    EngineConfig c;
    c.contextSwitchCost = 1;
    const auto r = simulate({proc("P1", 0, {3}), proc("P2", 0, {3})}, std::make_unique<FcfsScheduler>(), c);
    EXPECT_EQ(runSlices(r), (std::vector<Slice>{{"P1", 1, 4}, {"P2", 5, 8}}));
    EXPECT_EQ(byName(r, "P1").response, 1);
    EXPECT_EQ(byName(r, "P1").waiting, 1);
    EXPECT_EQ(byName(r, "P2").waiting, 5);
    EXPECT_EQ(byName(r, "P2").switchOverhead, 1);
    EXPECT_EQ(r.coreStats[0].busy, 6);
    EXPECT_EQ(r.coreStats[0].switching, 2);
    EXPECT_EQ(r.coreStats[0].idle, 0);
    EXPECT_DOUBLE_EQ(r.summary.cpuUtilization, 75.0);
    EXPECT_DOUBLE_EQ(r.summary.switchOverheadPct, 25.0);
    EXPECT_EQ(r.summary.contextSwitches, 2u);
}

TEST(ContextSwitch, InitialDispatchCanBeFree) {
    EngineConfig c;
    c.contextSwitchCost = 1;
    c.chargeInitialDispatch = false;
    const auto r = simulate({proc("P1", 0, {3}), proc("P2", 0, {3})}, std::make_unique<FcfsScheduler>(), c);
    EXPECT_EQ(runSlices(r), (std::vector<Slice>{{"P1", 0, 3}, {"P2", 4, 7}}));
    EXPECT_EQ(r.summary.contextSwitches, 1u);
}

TEST(ContextSwitch, RoundRobinOverheadGrowsAsQuantumShrinks) {
    // P1(5) P2(3), q=2, cost 1, free first load:
    // P1 0-2 | cs 2-3 | P2 3-5 | cs 5-6 | P1 6-8 | cs 8-9 | P2 9-10 | cs 10-11 | P1 11-12
    EngineConfig c;
    c.contextSwitchCost = 1;
    c.chargeInitialDispatch = false;
    const auto r = simulate({proc("P1", 0, {5}), proc("P2", 0, {3})}, std::make_unique<RoundRobinScheduler>(2), c);
    EXPECT_EQ(runSlices(r), (std::vector<Slice>{{"P1", 0, 2}, {"P2", 3, 5}, {"P1", 6, 8}, {"P2", 9, 10},
                                                {"P1", 11, 12}}));
    EXPECT_EQ(r.summary.contextSwitches, 4u);
    EXPECT_EQ(r.coreStats[0].switching, 4);
    EXPECT_NEAR(r.summary.cpuUtilization, 100.0 * 8 / 12, 1e-9);

    // Larger quantum on the same workload -> fewer switches, higher utilization
    EngineConfig c2 = c;
    const auto big = simulate({proc("P1", 0, {5}), proc("P2", 0, {3})},
                              std::make_unique<RoundRobinScheduler>(10), c2);
    EXPECT_LT(big.summary.contextSwitches, r.summary.contextSwitches);
    EXPECT_GT(big.summary.cpuUtilization, r.summary.cpuUtilization);
}

TEST(ContextSwitch, ArrivalDuringSwitchPreemptsAfterItCompletes) {
    // SRTF, cost 2. t0: switch to P1 (0-2). P2(2 ticks) arrives at t=1 during
    // the switch, which is not interruptible. At t=2 P1 starts and is
    // immediately preempted by the shorter P2: cs 2-4, P2 4-6, cs 6-8, P1 8-18.
    EngineConfig c;
    c.contextSwitchCost = 2;
    const auto r = simulate({proc("P1", 0, {10}), proc("P2", 1, {2})},
                            std::make_unique<ShortestJobScheduler>(true), c);
    EXPECT_EQ(runSlices(r), (std::vector<Slice>{{"P2", 4, 6}, {"P1", 8, 18}}));
    EXPECT_EQ(byName(r, "P1").preemptions, 1u);
    EXPECT_EQ(byName(r, "P1").completion, 18);
    EXPECT_EQ(byName(r, "P2").completion, 6);
    EXPECT_EQ(r.summary.contextSwitches, 3u);
    EXPECT_EQ(r.coreStats[0].switching, 6);
}

TEST(MultiCore, TwoCoresShareGlobalQueue) {
    // FCFS, 2 cores: core0 P1 0-4, core1 P2 0-4, P3 4-6 on core0
    EngineConfig c;
    c.cores = 2;
    const auto r = simulate({proc("P1", 0, {4}), proc("P2", 0, {4}), proc("P3", 0, {2})},
                            std::make_unique<FcfsScheduler>(), c);
    EXPECT_EQ(runSlices(r, 0), (std::vector<Slice>{{"P1", 0, 4}, {"P3", 4, 6}}));
    EXPECT_EQ(runSlices(r, 1), (std::vector<Slice>{{"P2", 0, 4}}));
    EXPECT_EQ(r.summary.makespan, 6);
    EXPECT_NEAR(r.summary.cpuUtilization, 100.0 * 10 / 12, 1e-9);
}

TEST(MultiCore, PreemptsTheWorstRunningProcess) {
    // Priority preemptive, 2 cores: B(p2) is picked first -> core0, A(p5) ->
    // core1. C(p1) arrives at 1 and must displace A (less important), not B.
    EngineConfig c;
    c.cores = 2;
    PriorityScheduler::Config pc;
    pc.preemptive = true;
    const auto r = simulate({proc("A", 0, {5}, 5), proc("B", 0, {5}, 2), proc("C", 1, {2}, 1)},
                            std::make_unique<PriorityScheduler>(pc), c);
    EXPECT_EQ(byName(r, "A").preemptions, 1u);
    EXPECT_EQ(byName(r, "B").preemptions, 0u);
    EXPECT_EQ(runSlices(r, 0), (std::vector<Slice>{{"B", 0, 5}}));
    EXPECT_EQ(runSlices(r, 1), (std::vector<Slice>{{"A", 0, 1}, {"C", 1, 3}, {"A", 3, 7}}));
}

TEST(Admission, MultiprogrammingLimitDefersArrivals) {
    // limit 1: B must wait in NEW until A exits
    EngineConfig c;
    c.maxActiveProcesses = 1;
    const auto r = simulate({proc("A", 0, {3}), proc("B", 1, {2})}, std::make_unique<FcfsScheduler>(), c);
    EXPECT_EQ(runSlices(r), (std::vector<Slice>{{"A", 0, 3}, {"B", 3, 5}}));
    bool deferred = false;
    for (const auto& e : r.log) deferred |= e.kind == LogEntry::Kind::AdmissionDeferred;
    EXPECT_TRUE(deferred);
}

TEST(Engine, RejectsBadConfigAndReuse) {
    EXPECT_THROW(SimulationEngine(EngineConfig{0}, std::make_unique<FcfsScheduler>()), InvalidOperation);
    EXPECT_THROW(SimulationEngine(EngineConfig{}, nullptr), InvalidOperation);
    SimulationEngine e(EngineConfig{}, std::make_unique<FcfsScheduler>());
    e.addProcess(proc("A", 0, {1}));
    (void)e.run();
    EXPECT_THROW((void)e.run(), InvalidOperation);
    EXPECT_THROW(e.addProcess(proc("B", 0, {1})), InvalidOperation);
}

TEST(Engine, EmptyWorkload) {
    const auto r = simulate({}, std::make_unique<FcfsScheduler>());
    EXPECT_TRUE(r.processes.empty());
    EXPECT_EQ(r.summary.makespan, 0);
}

// ---- Property checks on random workloads -------------------------------------

namespace {

std::vector<std::unique_ptr<IScheduler>> allPolicies() {
    std::vector<std::unique_ptr<IScheduler>> v;
    v.push_back(std::make_unique<FcfsScheduler>());
    v.push_back(std::make_unique<ShortestJobScheduler>(false));
    v.push_back(std::make_unique<ShortestJobScheduler>(true));
    v.push_back(std::make_unique<RoundRobinScheduler>(3));
    PriorityScheduler::Config np;
    v.push_back(std::make_unique<PriorityScheduler>(np));
    PriorityScheduler::Config p;
    p.preemptive = true;
    p.agingInterval = 7;
    v.push_back(std::make_unique<PriorityScheduler>(p));
    return v;
}

void checkInvariants(const SimulationResult& r, const std::vector<ProcessSpec>& w, int cores) {
    ASSERT_EQ(r.processes.size(), w.size());
    SimTime totalCpu = 0;
    for (const auto& p : r.processes) {
        totalCpu += p.totalCpu;
        EXPECT_EQ(p.waiting, p.readyTime) << r.algorithm << " " << p.name;  // documented identity
        EXPECT_GE(p.waiting, 0);
        EXPECT_GE(p.response, 0);
        EXPECT_EQ(p.turnaround, p.totalCpu + p.totalIo + p.waiting);
    }
    SimTime busy = 0;
    for (const auto& c : r.coreStats) {
        busy += c.busy;
        EXPECT_EQ(c.busy + c.switching + c.idle, r.summary.makespan);
    }
    EXPECT_EQ(busy, totalCpu) << r.algorithm;  // work conservation

    // Slices on one core never overlap; a process is never on two cores at once.
    std::map<CoreId, std::vector<GanttSlice>> perCore;
    std::map<Pid, std::vector<GanttSlice>> perPid;
    SimTime runPerPid = 0;
    for (const auto& g : r.gantt) {
        perCore[g.core].push_back(g);
        perPid[g.pid].push_back(g);
        if (g.kind == GanttSlice::Kind::Run) runPerPid += g.end - g.start;
        EXPECT_LT(g.start, g.end);
        EXPECT_LT(g.core, cores);
    }
    EXPECT_EQ(runPerPid, totalCpu);
    auto noOverlap = [&](std::vector<GanttSlice> v) {
        std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.start < b.start; });
        for (std::size_t i = 1; i < v.size(); ++i) EXPECT_LE(v[i - 1].end, v[i].start) << r.algorithm;
    };
    for (auto& [c, v] : perCore) noOverlap(v);
    for (auto& [p, v] : perPid) noOverlap(v);
}

}  // namespace

class RandomWorkload : public ::testing::TestWithParam<std::tuple<std::uint32_t, int, SimTime>> {};

TEST_P(RandomWorkload, InvariantsHoldForEveryPolicy) {
    const auto [seed, cores, cost] = GetParam();
    const auto w = randomWorkload(seed, 40);
    for (auto& policy : allPolicies()) {
        EngineConfig c;
        c.cores = cores;
        c.contextSwitchCost = cost;
        const auto r = simulate(w, std::move(policy), c);
        checkInvariants(r, w, cores);
    }
}

TEST_P(RandomWorkload, RunsAreDeterministic) {
    const auto [seed, cores, cost] = GetParam();
    const auto w = randomWorkload(seed, 40);
    EngineConfig c;
    c.cores = cores;
    c.contextSwitchCost = cost;
    const auto a = simulate(w, std::make_unique<RoundRobinScheduler>(4), c);
    const auto b = simulate(w, std::make_unique<RoundRobinScheduler>(4), c);
    EXPECT_EQ(a.gantt, b.gantt);
}

INSTANTIATE_TEST_SUITE_P(Seeds, RandomWorkload,
                         ::testing::Combine(::testing::Values(1u, 7u, 42u, 1234u),
                                            ::testing::Values(1, 2, 4), ::testing::Values(0, 1, 3)));
