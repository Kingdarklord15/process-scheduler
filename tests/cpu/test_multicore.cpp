// Phase 7: per-core ready queues, affinity, work stealing, load balancing.

#include <gtest/gtest.h>

#include <map>

#include "scheduler/fcfs.hpp"
#include "scheduler/mlfq.hpp"
#include "scheduler/per_core.hpp"
#include "scheduler/priority.hpp"
#include "scheduler/round_robin.hpp"
#include "scheduler/shortest_job.hpp"
#include "test_util.hpp"

using namespace sched;
using namespace sched::test;

namespace {

std::unique_ptr<PerCoreScheduler> perCoreFcfs(int cores, bool steal, SimTime balance = 0) {
    return std::make_unique<PerCoreScheduler>(PerCoreScheduler::Config{cores, steal, balance},
                                              [] { return std::make_unique<FcfsScheduler>(); });
}

ProcessSpec pinned(std::string name, SimTime arrival, std::vector<SimTime> bursts, std::uint64_t mask) {
    ProcessSpec s = proc(std::move(name), arrival, std::move(bursts));
    s.affinityMask = mask;
    return s;
}

const std::vector<ProcessSpec> kFour{proc("A", 0, {6}), proc("B", 0, {2}), proc("C", 0, {2}), proc("D", 0, {2})};

}  // namespace

TEST(PerCore, PlacementIsLeastLoadedAndQueuesAreSeparate) {
    // A->c0, B->c1, C->c0, D->c1 (round-robin by load). Without stealing core 1
    // goes idle at t=4 while C still waits behind A on core 0.
    EngineConfig c;
    c.cores = 2;
    const auto r = simulate(kFour, perCoreFcfs(2, false), c);
    EXPECT_EQ(runSlices(r, 0), (std::vector<Slice>{{"A", 0, 6}, {"C", 6, 8}}));
    EXPECT_EQ(runSlices(r, 1), (std::vector<Slice>{{"B", 0, 2}, {"D", 2, 4}}));
    EXPECT_EQ(r.summary.makespan, 8);
}

TEST(PerCore, WorkStealingUsesTheIdleCore) {
    // Same workload with stealing: core 1 steals C at t=4 -> makespan 6.
    EngineConfig c;
    c.cores = 2;
    auto policy = perCoreFcfs(2, true);
    const auto r = simulate(kFour, std::move(policy), c);
    EXPECT_EQ(runSlices(r, 1), (std::vector<Slice>{{"B", 0, 2}, {"D", 2, 4}, {"C", 4, 6}}));
    EXPECT_EQ(r.summary.makespan, 6);
}

TEST(PerCore, SharedQueueMatchesStealingHere) {
    EngineConfig c;
    c.cores = 2;
    const auto r = simulate(kFour, std::make_unique<FcfsScheduler>(), c);
    EXPECT_EQ(r.summary.makespan, 6);
}

TEST(Affinity, PinnedProcessOnlyRunsOnAllowedCore) {
    EngineConfig c;
    c.cores = 2;
    // Both pinned to core 1: they serialize there while core 0 stays idle,
    // and stealing must not move them.
    const auto r = simulate({pinned("X", 0, {3}, 0b10), pinned("Y", 0, {3}, 0b10)}, perCoreFcfs(2, true), c);
    EXPECT_TRUE(runSlices(r, 0).empty());
    EXPECT_EQ(runSlices(r, 1), (std::vector<Slice>{{"X", 0, 3}, {"Y", 3, 6}}));
}

TEST(Affinity, GlobalQueuePolicyRejectsRestrictedAffinity) {
    EngineConfig c;
    c.cores = 2;
    EXPECT_THROW((void)simulate({pinned("X", 0, {3}, 0b10)}, std::make_unique<FcfsScheduler>(), c),
                 InvalidOperation);
}

TEST(Affinity, MaskWithNoExistingCoreIsRejected) {
    EngineConfig c;
    c.cores = 2;
    EXPECT_THROW((void)simulate({pinned("X", 0, {3}, 0b100)}, perCoreFcfs(2, true), c), InvalidOperation);
    EXPECT_THROW((void)simulate({pinned("Z", 0, {3}, 0)}, perCoreFcfs(2, true), c), InvalidProcessSpec);
}

TEST(Affinity, IoReturnsToLastCore) {
    // A: CPU2 IO1 CPU2 on core 0 (placed first). B keeps core 1 busy.
    // A comes back to core 0 (cache affinity), so no migration.
    EngineConfig c;
    c.cores = 2;
    const auto r = simulate({proc("A", 0, {2, 1, 2}), proc("B", 0, {10})}, perCoreFcfs(2, true), c);
    EXPECT_EQ(runSlices(r, 0), (std::vector<Slice>{{"A", 0, 2}, {"A", 3, 5}}));
    EXPECT_EQ(byName(r, "A").migrations, 0u);
}

TEST(LoadBalancing, MovesProcessesFromLongestToShortestQueue) {
    PerCoreScheduler s(PerCoreScheduler::Config{2, false, 5}, [] { return std::make_unique<FcfsScheduler>(); });
    auto view = [](Pid pid, std::uint64_t mask) { return ProcessView{pid, 0, 0, 0, 5, 5, 5, 0, "default", mask}; };
    // Each process first arrives pinned to core 0, runs there and blocks...
    for (Pid pid = 1; pid <= 4; ++pid) {
        s.enqueue(view(pid, 0b01), ReadyReason::Arrival, 0);
        ASSERT_EQ(s.pickNext(0, 0), pid);
        s.onDispatched(view(pid, 0b01), 0, 0);
        s.onBlocked(view(pid, 0b01), 1);
    }
    // ...then returns from I/O allowed anywhere: back to its last core (0).
    for (Pid pid = 1; pid <= 4; ++pid) s.enqueue(view(pid, 0b11), ReadyReason::IoCompletion, 2);
    EXPECT_EQ(s.queueLength(0), 4u);
    EXPECT_EQ(s.queueLength(1), 0u);
    EXPECT_EQ(s.nextTimer(2), 5);
    s.onTimer(5);
    EXPECT_EQ(s.queueLength(0), 2u);
    EXPECT_EQ(s.queueLength(1), 2u);
    EXPECT_EQ(s.balanceMoves(), 2u);
    EXPECT_EQ(s.readyOrder(), (std::vector<Pid>{1, 2, 4, 3}));  // moved from the back, in order
}

TEST(LoadBalancing, ImprovesMakespanWhenIoPilesWorkOnOneCore) {
    // Per-core queues without stealing on a random I/O-heavy workload:
    // periodic balancing shortens the makespan (I/O returns pile work on
    // the core a process last used).
    EngineConfig c;
    c.cores = 4;
    const auto w = randomWorkload(5, 60);
    const auto none = simulate(w, perCoreFcfs(4, false, 0), c);
    const auto bal = simulate(w, perCoreFcfs(4, false, 3), c);
    EXPECT_LE(bal.summary.makespan, none.summary.makespan);
}

TEST(PerCore, OneCoreBehavesExactlyLikeTheGlobalQueue) {
    const auto w = randomWorkload(11, 40);
    EngineConfig c;
    c.contextSwitchCost = 1;
    auto makePairs = [] {
        std::vector<std::pair<std::unique_ptr<IScheduler>, std::unique_ptr<IScheduler>>> v;
        v.emplace_back(std::make_unique<FcfsScheduler>(), perCoreFcfs(1, true));
        v.emplace_back(std::make_unique<RoundRobinScheduler>(3),
                       std::make_unique<PerCoreScheduler>(PerCoreScheduler::Config{1, true, 0},
                                                          [] { return std::make_unique<RoundRobinScheduler>(3); }));
        v.emplace_back(std::make_unique<ShortestJobScheduler>(true),
                       std::make_unique<PerCoreScheduler>(PerCoreScheduler::Config{1, true, 0},
                                                          [] { return std::make_unique<ShortestJobScheduler>(true); }));
        return v;
    };
    for (auto& [global, perCore] : makePairs()) {
        const auto a = simulate(w, std::move(global), c);
        const auto b = simulate(w, std::move(perCore), c);
        EXPECT_EQ(a.gantt, b.gantt) << a.algorithm;
    }
}

class PerCoreRandom : public ::testing::TestWithParam<std::uint32_t> {};

TEST_P(PerCoreRandom, InvariantsWithAffinityStealingAndBalancing) {
    auto w = randomWorkload(GetParam(), 60);
    std::mt19937 rng(GetParam());
    for (auto& s : w) {
        if (rng() % 3 == 0) s.affinityMask = 1ULL << (rng() % 4);  // pin a third of them
    }
    const std::vector<PerCoreScheduler::Factory> factories{
        [] { return std::make_unique<FcfsScheduler>(); },
        [] { return std::make_unique<RoundRobinScheduler>(3); },
        [] { return std::make_unique<ShortestJobScheduler>(true); },
        [] {
            PriorityScheduler::Config pc;
            pc.preemptive = true;
            pc.agingInterval = 5;
            return std::make_unique<PriorityScheduler>(pc);
        },
        [] { return std::make_unique<MlfqScheduler>(MlfqScheduler::Config{{2, 4}, true, 20, 8}); },
    };
    for (const auto& f : factories) {
        for (bool steal : {false, true}) {
            for (SimTime balance : {SimTime{0}, SimTime{4}}) {
                EngineConfig c;
                c.cores = 4;
                c.contextSwitchCost = 1;
                const auto r = simulate(w, std::make_unique<PerCoreScheduler>(
                                               PerCoreScheduler::Config{4, steal, balance}, f), c);
                SimTime cpu = 0, busy = 0;
                std::map<Pid, std::uint64_t> mask;
                for (std::size_t i = 0; i < w.size(); ++i) mask[static_cast<Pid>(i + 1)] = w[i].affinityMask;
                for (const auto& p : r.processes) {
                    cpu += p.totalCpu;
                    EXPECT_EQ(p.waiting, p.readyTime);
                }
                for (const auto& cs : r.coreStats) busy += cs.busy;
                EXPECT_EQ(cpu, busy) << r.algorithm;
                std::map<Pid, std::vector<GanttSlice>> perPid;
                for (const auto& g : r.gantt) {
                    EXPECT_TRUE((mask[g.pid] >> g.core) & 1U) << r.algorithm << " affinity violated";
                    perPid[g.pid].push_back(g);
                }
                for (auto& [pid, v] : perPid) {
                    std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.start < b.start; });
                    for (std::size_t i = 1; i < v.size(); ++i) EXPECT_LE(v[i - 1].end, v[i].start);
                }
            }
        }
    }
}

INSTANTIATE_TEST_SUITE_P(Seeds, PerCoreRandom, ::testing::Values(2u, 17u, 314u));
