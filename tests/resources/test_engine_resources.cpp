// Phases 8-9 in the engine: processes acquire and release resources while
// running; deadlock detection / recovery / avoidance; memory admission;
// priority inversion and priority inheritance. All schedules hand-computed.

#include <gtest/gtest.h>

#include <map>

#include "scheduler/fcfs.hpp"
#include "scheduler/mlfq.hpp"
#include "scheduler/priority.hpp"
#include "scheduler/round_robin.hpp"
#include "test_util.hpp"

using namespace sched;
using namespace sched::test;
using K = ResourceAction::Kind;

namespace {

constexpr ResourceId R1 = 0, R2 = 1;

ProcessSpec withScript(ProcessSpec s, std::vector<ResourceAction> script) {
    s.resources = std::move(script);
    return s;
}

// P1: R1 at 0, R2 at 2, release both at 6 (CPU 10)
// P2: R2 at 0, R1 at 2, release both at 6 (CPU 10)
std::vector<ProcessSpec> crossedLocks() {
    return {withScript(proc("P1", 0, {10}), {{K::Acquire, 0, R1}, {K::Acquire, 2, R2}, {K::Release, 6, R1},
                                             {K::Release, 6, R2}}),
            withScript(proc("P2", 0, {10}), {{K::Acquire, 0, R2}, {K::Acquire, 2, R1}, {K::Release, 6, R1},
                                             {K::Release, 6, R2}})};
}

EngineConfig twoCoresTwoLocks(DeadlockHandling h) {
    EngineConfig c;
    c.cores = 2;
    c.resourceTypes = {{"R1", 1}, {"R2", 1}};
    c.deadlockHandling = h;
    return c;
}

int count(const SimulationResult& r, LogEntry::Kind k) {
    int n = 0;
    for (const auto& e : r.log) n += e.kind == k;
    return n;
}

}  // namespace

TEST(EngineDeadlock, DetectStopsAndReports) {
    // Both run in parallel and take one lock each at t=0. At t=2 each asks for
    // the other's lock: circular wait.
    const auto r = simulate(crossedLocks(), std::make_unique<FcfsScheduler>(), twoCoresTwoLocks(DeadlockHandling::Detect));
    ASSERT_TRUE(r.stoppedOnDeadlock);
    ASSERT_EQ(r.deadlocks.size(), 1u);
    const auto& d = r.deadlocks[0];
    EXPECT_EQ(d.time, 2);
    EXPECT_EQ(d.processes, (std::vector<Pid>{1, 2}));
    EXPECT_EQ(d.cycles, (std::vector<std::vector<Pid>>{{1, 2}}));
    EXPECT_EQ(d.action, "stopped");
    EXPECT_TRUE(d.mutualExclusion && d.holdAndWait && d.noPreemption && d.circularWait);
    EXPECT_NE(d.state.find("P1->P2"), std::string::npos);
    EXPECT_FALSE(byName(r, "P1").finished);
    EXPECT_EQ(r.summary.completed, 0u);
}

TEST(EngineDeadlock, TerminateKillsOneVictimAndTheOtherFinishes) {
    // Victim: equal priority and progress -> highest PID (P2). P1 gets R2 at
    // t=2 and runs to completion at t=10.
    const auto r = simulate(crossedLocks(), std::make_unique<FcfsScheduler>(),
                            twoCoresTwoLocks(DeadlockHandling::Terminate));
    EXPECT_FALSE(r.stoppedOnDeadlock);
    ASSERT_EQ(r.deadlocks.size(), 1u);
    EXPECT_EQ(r.deadlocks[0].victims, (std::vector<Pid>{2}));
    EXPECT_TRUE(byName(r, "P2").killed);
    EXPECT_TRUE(byName(r, "P1").finished);
    EXPECT_EQ(byName(r, "P1").completion, 10);
    EXPECT_EQ(r.summary.completed, 1u);
    EXPECT_EQ(r.summary.killed, 1u);
}

TEST(EngineDeadlock, VictimIsTheLeastImportantProcess) {
    auto w = crossedLocks();
    w[0].priority = 5;  // P1 less important (lower number = higher priority)
    w[1].priority = 1;
    const auto r = simulate(w, std::make_unique<FcfsScheduler>(), twoCoresTwoLocks(DeadlockHandling::Terminate));
    EXPECT_EQ(r.deadlocks[0].victims, (std::vector<Pid>{1}));
}

TEST(EngineDeadlock, PreemptTakesResourcesAndBothFinish) {
    // P2's R2 is preempted at t=2; P1 continues and releases both at t=6; P2
    // gets R1+R2 back at t=6 and runs on core 1 for its remaining 8 ticks:
    // its release step at cpu 6 is at t=10, exit at t=14.
    const auto r = simulate(crossedLocks(), std::make_unique<FcfsScheduler>(),
                            twoCoresTwoLocks(DeadlockHandling::Preempt));
    ASSERT_EQ(r.deadlocks.size(), 1u);
    EXPECT_EQ(r.deadlocks[0].victims, (std::vector<Pid>{2}));
    EXPECT_FALSE(r.deadlocks[0].noPreemption);
    EXPECT_EQ(byName(r, "P1").completion, 10);
    EXPECT_EQ(byName(r, "P2").completion, 14);
    EXPECT_EQ(r.summary.completed, 2u);
    EXPECT_EQ(count(r, LogEntry::Kind::ResourcePreempted), 1);
}

TEST(EngineDeadlock, BankerAvoidsTheDeadlockEntirely) {
    // P1 takes R1 at t=0. P2's R2 request at t=0 is refused (unsafe) even
    // though R2 is free, so P2 waits. P1 finishes its critical section and
    // releases at t=6; P2 then runs 6-16 (gets R1 at its cpu 2 = t 8).
    const auto r = simulate(crossedLocks(), std::make_unique<FcfsScheduler>(),
                            twoCoresTwoLocks(DeadlockHandling::Avoid));
    EXPECT_TRUE(r.deadlocks.empty());
    EXPECT_EQ(byName(r, "P1").completion, 10);
    EXPECT_EQ(byName(r, "P2").completion, 16);
    EXPECT_EQ(runSlices(r, 1), (std::vector<Slice>{{"P2", 6, 16}}));
}

TEST(EngineResources, WaitingIsAStateAndCountsAsBlocked) {
    // One core. A holds R1 from cpu 0 to 4; B wants R1 at its cpu 1.
    // RR q=2: A 0-2, B 2-3 (blocks on R1 at its cpu 1), A 3-5 reaches cpu 4
    // at t=5 and releases R1 -> B ready at 5; A's quantum also ends at 5 and
    // it is queued behind B: B 5-7, A 7-8.
    EngineConfig c;
    c.resourceTypes = {{"R1", 1}};
    const std::vector<ProcessSpec> w{withScript(proc("A", 0, {5}), {{K::Acquire, 0, R1}, {K::Release, 4, R1}}),
                                     withScript(proc("B", 0, {3}), {{K::Acquire, 1, R1}, {K::Release, 2, R1}})};
    const auto r = simulate(w, std::make_unique<RoundRobinScheduler>(2), c);
    EXPECT_EQ(runSlices(r), (std::vector<Slice>{{"A", 0, 2}, {"B", 2, 3}, {"A", 3, 5}, {"B", 5, 7}, {"A", 7, 8}}));
    EXPECT_EQ(count(r, LogEntry::Kind::ResourceWait), 1);
    EXPECT_EQ(count(r, LogEntry::Kind::ResourceGranted), 1);
    // B was WAITING 3..5 on the resource: waiting time (spec formula) counts
    // it, READY time (0-2 only) does not.
    const auto b = byName(r, "B");
    EXPECT_EQ(b.turnaround, 7);
    EXPECT_EQ(b.waiting, 4);    // 7 - 3 CPU
    EXPECT_EQ(b.readyTime, 2);
}

TEST(EngineResources, InvalidScriptsAreRejected) {
    EngineConfig c;
    c.resourceTypes = {{"R1", 1}};
    auto bad = withScript(proc("X", 0, {3}), {{K::Acquire, 3, R1}});  // at the last tick
    EXPECT_THROW((void)simulate({bad}, std::make_unique<FcfsScheduler>(), c), InvalidProcessSpec);
    auto overRelease = withScript(proc("Y", 0, {3}), {{K::Release, 1, R1}});
    EXPECT_THROW((void)simulate({overRelease}, std::make_unique<FcfsScheduler>(), c), InvalidProcessSpec);
    auto unknown = withScript(proc("Z", 0, {3}), {{K::Acquire, 0, 5}});
    EXPECT_THROW((void)simulate({unknown}, std::make_unique<FcfsScheduler>(), c), InvalidProcessSpec);
}

TEST(EngineMemory, AdmissionWaitsForMemory) {
    // 100 KB machine: A (70) runs; B (50) must wait in NEW until A exits.
    EngineConfig c;
    c.memoryCapacity = 100;
    auto a = proc("A", 0, {4});
    a.memoryKb = 70;
    auto b = proc("B", 1, {2});
    b.memoryKb = 50;
    auto small = proc("C", 1, {1});
    small.memoryKb = 10;  // fits, but must not overtake B (FIFO admission)
    const auto r = simulate({a, b, small}, std::make_unique<FcfsScheduler>(), c);
    EXPECT_EQ(runSlices(r), (std::vector<Slice>{{"A", 0, 4}, {"B", 4, 6}, {"C", 6, 7}}));
    EXPECT_EQ(r.peakMemory, 70);
    auto huge = proc("H", 0, {1});
    huge.memoryKb = 101;
    EXPECT_THROW((void)simulate({huge}, std::make_unique<FcfsScheduler>(), c), InvalidOperation);
}

// ---- Phase 9: priority inversion ------------------------------------------------

namespace {

// L (prio 5) locks R at its cpu 1 and unlocks at cpu 5 (CPU 6).
// H (prio 1) arrives at 2 and needs R at its cpu 1 (CPU 3, unlock at 2).
// M (prio 3) arrives at 3: 6 ticks of pure CPU.
std::vector<ProcessSpec> inversionWorkload() {
    return {withScript(proc("L", 0, {6}, 5), {{K::Acquire, 1, 0}, {K::Release, 5, 0}}),
            withScript(proc("H", 2, {3}, 1), {{K::Acquire, 1, 0}, {K::Release, 2, 0}}),
            proc("M", 3, {6}, 3)};
}

SimulationResult runInversion(bool inheritance) {
    EngineConfig c;
    c.resourceTypes = {{"R", 1}};
    c.priorityInheritance = inheritance;
    PriorityScheduler::Config pc;
    pc.preemptive = true;
    return simulate(inversionWorkload(), std::make_unique<PriorityScheduler>(pc), c);
}

}  // namespace

TEST(PriorityInversion, WithoutInheritanceMediumDelaysHigh) {
    // L 0-2 (locks R at 1); H preempts at 2, runs 2-3, blocks on R.
    // M arrives at 3 and, being above L, runs 3-9 while H waits: inversion.
    // L 9-12 unlocks at 12; H 12-14; L 14-15.
    const auto r = runInversion(false);
    EXPECT_EQ(runSlices(r), (std::vector<Slice>{{"L", 0, 2}, {"H", 2, 3}, {"M", 3, 9}, {"L", 9, 12},
                                                {"H", 12, 14}, {"L", 14, 15}}));
    EXPECT_EQ(byName(r, "H").completion, 14);
}

TEST(PriorityInversion, InheritanceBoundsTheDelay) {
    // At t=3 L inherits H's priority 1, so M cannot run first: L 3-6 unlocks
    // at 6 (priority restored), H 6-8, M 8-14, L 14-15.
    const auto r = runInversion(true);
    EXPECT_EQ(runSlices(r), (std::vector<Slice>{{"L", 0, 2}, {"H", 2, 3}, {"L", 3, 6}, {"H", 6, 8},
                                                {"M", 8, 14}, {"L", 14, 15}}));
    EXPECT_EQ(byName(r, "H").completion, 8);
    EXPECT_EQ(count(r, LogEntry::Kind::PriorityInherit), 1);
    EXPECT_EQ(count(r, LogEntry::Kind::PriorityRestore), 1);
}

TEST(PriorityInversion, InheritanceFollowsChains) {
    // C (prio 9) holds R2; B (prio 5) holds R1 and waits for R2; A (prio 1)
    // waits for R1. Both B and C must run at priority 1.
    EngineConfig c;
    c.resourceTypes = {{"R1", 1}, {"R2", 1}};
    c.priorityInheritance = true;
    PriorityScheduler::Config pc;
    pc.preemptive = true;
    const std::vector<ProcessSpec> w{
        withScript(proc("C", 0, {4}, 9), {{K::Acquire, 0, R2}, {K::Release, 3, R2}}),
        withScript(proc("B", 1, {4}, 5), {{K::Acquire, 0, R1}, {K::Acquire, 1, R2}, {K::Release, 3, R2},
                                          {K::Release, 3, R1}}),
        withScript(proc("A", 3, {2}, 1), {{K::Acquire, 0, R1}, {K::Release, 1, R1}}),
        proc("M", 3, {10}, 3)};
    const auto r = simulate(w, std::make_unique<PriorityScheduler>(pc), c);
    // C 0-1; B preempts at 1 (takes R1), blocks on R2 at t=2 -> C inherits 5.
    // A arrives at 3 and blocks on R1 -> B inherits 1 and, through B's wait
    // for R2, so does C. M (prio 3) therefore cannot run until A is done.
    bool cInherited1 = false;
    for (const auto& e : r.log) {
        if (e.kind == LogEntry::Kind::PriorityInherit && e.pid == 1 && e.value == 1) cInherited1 = true;
    }
    EXPECT_TRUE(cInherited1);
    // M never runs before A is done.
    EXPECT_LT(byName(r, "A").completion, byName(r, "M").firstRun + 1);
}

// ---- Property tests ------------------------------------------------------------------

class ResourceRandom : public ::testing::TestWithParam<std::uint32_t> {};

TEST_P(ResourceRandom, EveryHandlingModeTerminatesCorrectly) {
    std::mt19937 rng(GetParam());
    auto w = randomWorkload(GetParam(), 25, 3);
    for (auto& s : w) {
        // Random nested lock scripts over 3 single-instance resources.
        const SimTime cpu = s.bursts.totalCpu();
        if (cpu < 3) continue;
        const auto a = static_cast<ResourceId>(rng() % 3);
        const auto b = static_cast<ResourceId>((static_cast<unsigned>(a) + 1 + rng() % 2) % 3);
        const SimTime t1 = static_cast<SimTime>(rng() % static_cast<unsigned>(cpu - 2));
        const SimTime t2 = t1 + 1;
        s.resources = {{K::Acquire, t1, a}, {K::Acquire, t2, b}, {K::Release, cpu, b}, {K::Release, cpu, a}};
    }
    for (auto h : {DeadlockHandling::Terminate, DeadlockHandling::Preempt, DeadlockHandling::Avoid,
                   DeadlockHandling::Detect}) {
        for (int cores : {1, 3}) {
            for (bool inherit : {false, true}) {
                EngineConfig c;
                c.cores = cores;
                c.contextSwitchCost = 1;
                c.resourceTypes = {{"A", 1}, {"B", 1}, {"C", 1}};
                c.deadlockHandling = h;
                c.priorityInheritance = inherit;
                PriorityScheduler::Config pc;
                pc.preemptive = true;
                const auto r = simulate(w, std::make_unique<PriorityScheduler>(pc), c);
                if (h == DeadlockHandling::Avoid) {
                    EXPECT_TRUE(r.deadlocks.empty());
                }
                if (h != DeadlockHandling::Detect) {
                    EXPECT_FALSE(r.stoppedOnDeadlock);
                    EXPECT_EQ(r.summary.completed + r.summary.killed, w.size());
                }
                if (h == DeadlockHandling::Preempt || h == DeadlockHandling::Avoid) {
                    EXPECT_EQ(r.summary.completed, w.size());
                }
                // No process is ever in two places at once.
                std::map<Pid, std::vector<GanttSlice>> perPid;
                for (const auto& g : r.gantt) perPid[g.pid].push_back(g);
                for (auto& [pid, v] : perPid) {
                    std::sort(v.begin(), v.end(), [](auto& x, auto& y) { return x.start < y.start; });
                    for (std::size_t i = 1; i < v.size(); ++i) EXPECT_LE(v[i - 1].end, v[i].start);
                }
                for (const auto& p : r.processes) {
                    if (p.finished) {
                        EXPECT_EQ(p.turnaround, p.totalCpu + p.totalIo + p.waiting);
                    }
                }
            }
        }
    }
}

INSTANTIATE_TEST_SUITE_P(Seeds, ResourceRandom, ::testing::Values(1u, 5u, 77u, 500u, 9001u));

TEST(EngineResources, CoreIsRefilledWhenDispatchedProcessBlocksImmediately) {
    // Regression: X holds R. Y is dispatched and blocks on R at its very
    // first step; the core must immediately take Z instead of idling forever.
    EngineConfig c;
    c.resourceTypes = {{"R", 1}};
    const std::vector<ProcessSpec> w{withScript(proc("X", 0, {6}), {{K::Acquire, 0, 0}, {K::Release, 5, 0}}),
                                     withScript(proc("Y", 0, {2}), {{K::Acquire, 0, 0}, {K::Release, 1, 0}}),
                                     proc("Z", 0, {3})};
    const auto r = simulate(w, std::make_unique<RoundRobinScheduler>(2), c);
    // RR q=2: X 0-2 (holds R); Y is dispatched at 2 and blocks at once, so Z
    // runs 2-4; X 4-6; Z 6-7 exits; X 7-9 releases R at t=8 (Y granted) and
    // finishes its 6 ticks at 9; Y 9-11.
    EXPECT_EQ(runSlices(r), (std::vector<Slice>{{"X", 0, 2}, {"Z", 2, 4}, {"X", 4, 6}, {"Z", 6, 7}, {"X", 7, 9},
                                                {"Y", 9, 11}}));
}
