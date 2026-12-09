// Hand-computed schedules for the Phase 2 policies (single core, no switch
// cost unless stated). Classic workloads are from Silberschatz et al.,
// "Operating System Concepts", ch. 5; every expected value was worked out by
// hand and is commented next to the assertion.

#include <gtest/gtest.h>

#include "scheduler/fcfs.hpp"
#include "scheduler/priority.hpp"
#include "scheduler/round_robin.hpp"
#include "scheduler/shortest_job.hpp"
#include "test_util.hpp"

using namespace sched;
using namespace sched::test;

namespace {
EngineConfig noCost() {
    EngineConfig c;
    c.contextSwitchCost = 0;
    return c;
}
}  // namespace

TEST(Fcfs, ConvoyEffect) {
    // P1(24) P2(3) P3(3), all at t=0  ->  P1 0-24, P2 24-27, P3 27-30
    const auto r = simulate({proc("P1", 0, {24}), proc("P2", 0, {3}), proc("P3", 0, {3})},
                            std::make_unique<FcfsScheduler>(), noCost());
    EXPECT_EQ(runSlices(r), (std::vector<Slice>{{"P1", 0, 24}, {"P2", 24, 27}, {"P3", 27, 30}}));
    EXPECT_EQ(byName(r, "P1").waiting, 0);
    EXPECT_EQ(byName(r, "P2").waiting, 24);
    EXPECT_EQ(byName(r, "P3").waiting, 27);
    EXPECT_DOUBLE_EQ(r.summary.avgWaiting, 17.0);
    EXPECT_DOUBLE_EQ(r.summary.avgTurnaround, 27.0);  // (24+27+30)/3
    EXPECT_DOUBLE_EQ(r.summary.cpuUtilization, 100.0);
    EXPECT_EQ(r.summary.preemptions, 0u);
    EXPECT_EQ(r.summary.contextSwitches, 3u);  // every load counts, incl. the first
}

TEST(Fcfs, SimultaneousArrivalsTieBreakByPid) {
    const auto r = simulate({proc("A", 0, {2}), proc("B", 0, {2}), proc("C", 0, {2})},
                            std::make_unique<FcfsScheduler>(), noCost());
    EXPECT_EQ(runSlices(r), (std::vector<Slice>{{"A", 0, 2}, {"B", 2, 4}, {"C", 4, 6}}));
}

TEST(Fcfs, IdleGapBeforeLateArrival) {
    // P1 0-2, CPU idle 2-5, P2 5-8
    const auto r = simulate({proc("P1", 0, {2}), proc("P2", 5, {3})}, std::make_unique<FcfsScheduler>(),
                            noCost());
    EXPECT_EQ(runSlices(r), (std::vector<Slice>{{"P1", 0, 2}, {"P2", 5, 8}}));
    EXPECT_EQ(r.summary.makespan, 8);
    EXPECT_EQ(r.coreStats[0].idle, 3);
    EXPECT_NEAR(r.summary.cpuUtilization, 62.5, 1e-9);  // 5 busy / 8
}

TEST(Fcfs, SingleProcess) {
    const auto r = simulate({proc("Only", 3, {4})}, std::make_unique<FcfsScheduler>(), noCost());
    const auto& p = byName(r, "Only");
    EXPECT_EQ(p.completion, 7);
    EXPECT_EQ(p.turnaround, 4);
    EXPECT_EQ(p.waiting, 0);
    EXPECT_EQ(p.response, 0);
}

TEST(Sjf, NonPreemptive) {
    // P1(0,8) P2(1,4) P3(2,9) P4(3,5)
    // t0 only P1 -> P1 0-8; then P2(4) 8-12, P4(5) 12-17, P3(9) 17-26
    const auto r = simulate({proc("P1", 0, {8}), proc("P2", 1, {4}), proc("P3", 2, {9}), proc("P4", 3, {5})},
                            std::make_unique<ShortestJobScheduler>(false), noCost());
    EXPECT_EQ(runSlices(r),
              (std::vector<Slice>{{"P1", 0, 8}, {"P2", 8, 12}, {"P4", 12, 17}, {"P3", 17, 26}}));
    EXPECT_DOUBLE_EQ(r.summary.avgWaiting, 7.75);  // (0 + 7 + 15 + 9) / 4
    EXPECT_EQ(r.summary.preemptions, 0u);
}

TEST(Sjf, EqualBurstsFallBackToFcfs) {
    const auto r = simulate({proc("A", 0, {5}), proc("B", 1, {3}), proc("C", 2, {3})},
                            std::make_unique<ShortestJobScheduler>(false), noCost());
    // A 0-5, then B and C tie at 3: B entered the ready queue first
    EXPECT_EQ(runSlices(r), (std::vector<Slice>{{"A", 0, 5}, {"B", 5, 8}, {"C", 8, 11}}));
}

TEST(Srtf, PreemptsOnShorterArrival) {
    // Same workload: P1 0-1, P2 1-5, P4 5-10, P1 10-17, P3 17-26
    const auto r = simulate({proc("P1", 0, {8}), proc("P2", 1, {4}), proc("P3", 2, {9}), proc("P4", 3, {5})},
                            std::make_unique<ShortestJobScheduler>(true), noCost());
    EXPECT_EQ(runSlices(r), (std::vector<Slice>{{"P1", 0, 1}, {"P2", 1, 5}, {"P4", 5, 10}, {"P1", 10, 17},
                                                {"P3", 17, 26}}));
    EXPECT_EQ(byName(r, "P1").waiting, 9);
    EXPECT_EQ(byName(r, "P2").waiting, 0);
    EXPECT_EQ(byName(r, "P3").waiting, 15);
    EXPECT_EQ(byName(r, "P4").waiting, 2);
    EXPECT_DOUBLE_EQ(r.summary.avgWaiting, 6.5);
    EXPECT_EQ(byName(r, "P1").preemptions, 1u);
    EXPECT_EQ(r.summary.preemptions, 1u);
}

TEST(Srtf, EqualRemainingDoesNotPreempt) {
    // P1 has 3 left at t=2 when P2(3) arrives: strictly shorter is required
    const auto r = simulate({proc("P1", 0, {5}), proc("P2", 2, {3})},
                            std::make_unique<ShortestJobScheduler>(true), noCost());
    EXPECT_EQ(runSlices(r), (std::vector<Slice>{{"P1", 0, 5}, {"P2", 5, 8}}));
}

TEST(RoundRobin, Quantum4) {
    // P1(24) P2(3) P3(3) q=4: P1 0-4, P2 4-7, P3 7-10, P1 10-30 (slice renewed, alone)
    const auto r = simulate({proc("P1", 0, {24}), proc("P2", 0, {3}), proc("P3", 0, {3})},
                            std::make_unique<RoundRobinScheduler>(4), noCost());
    EXPECT_EQ(runSlices(r), (std::vector<Slice>{{"P1", 0, 4}, {"P2", 4, 7}, {"P3", 7, 10}, {"P1", 10, 30}}));
    EXPECT_EQ(byName(r, "P1").waiting, 6);
    EXPECT_EQ(byName(r, "P2").waiting, 4);
    EXPECT_EQ(byName(r, "P3").waiting, 7);
    EXPECT_EQ(byName(r, "P1").preemptions, 1u);  // renewals are not preemptions
    EXPECT_EQ(byName(r, "P1").dispatches, 2u);
}

TEST(RoundRobin, ArrivalBeatsExpiredProcessAtSameInstant) {
    // q=2: P1 0-2; at t=2 P1's quantum expires AND P2 arrives.
    // Rule: the arrival is queued first -> P2 2-4, P1 4-6.
    const auto r = simulate({proc("P1", 0, {4}), proc("P2", 2, {2})},
                            std::make_unique<RoundRobinScheduler>(2), noCost());
    EXPECT_EQ(runSlices(r), (std::vector<Slice>{{"P1", 0, 2}, {"P2", 2, 4}, {"P1", 4, 6}}));
}

TEST(RoundRobin, IncompleteBurstsRotate) {
    // q=3: A(5) B(4) C(2) at 0: A 0-3, B 3-6, C 6-8, A 8-10, B 10-11
    const auto r = simulate({proc("A", 0, {5}), proc("B", 0, {4}), proc("C", 0, {2})},
                            std::make_unique<RoundRobinScheduler>(3), noCost());
    EXPECT_EQ(runSlices(r),
              (std::vector<Slice>{{"A", 0, 3}, {"B", 3, 6}, {"C", 6, 8}, {"A", 8, 10}, {"B", 10, 11}}));
}

TEST(RoundRobin, RejectsBadQuantum) {
    EXPECT_THROW(RoundRobinScheduler(0), InvalidOperation);
}

TEST(Priority, NonPreemptiveLowerIsHigher) {
    // P1(10,p3) P2(1,p1) P3(2,p4) P4(1,p5) P5(5,p2), all at 0
    // P2 0-1, P5 1-6, P1 6-16, P3 16-18, P4 18-19  -> avg wait (6+0+16+18+1)/5 = 8.2
    const auto r = simulate({proc("P1", 0, {10}, 3), proc("P2", 0, {1}, 1), proc("P3", 0, {2}, 4),
                             proc("P4", 0, {1}, 5), proc("P5", 0, {5}, 2)},
                            std::make_unique<PriorityScheduler>(PriorityScheduler::Config{}), noCost());
    EXPECT_EQ(runSlices(r), (std::vector<Slice>{{"P2", 0, 1}, {"P5", 1, 6}, {"P1", 6, 16}, {"P3", 16, 18},
                                                {"P4", 18, 19}}));
    EXPECT_DOUBLE_EQ(r.summary.avgWaiting, 8.2);
}

TEST(Priority, HigherIsHigherDirection) {
    PriorityScheduler::Config c;
    c.direction = PriorityDirection::HigherIsHigher;
    const auto r = simulate({proc("Low", 0, {2}, 1), proc("High", 0, {2}, 9)},
                            std::make_unique<PriorityScheduler>(c), noCost());
    EXPECT_EQ(runSlices(r), (std::vector<Slice>{{"High", 0, 2}, {"Low", 2, 4}}));
}

TEST(Priority, PreemptiveTakesCoreOnlyForStrictlyHigher) {
    PriorityScheduler::Config c;
    c.preemptive = true;
    // P1(0,5,p3) P2(2,2,p1) P3(3,2,p3): P1 0-2, P2 2-4, P1 4-7 (P3 equal: no preempt), P3 7-9
    const auto r = simulate({proc("P1", 0, {5}, 3), proc("P2", 2, {2}, 1), proc("P3", 3, {2}, 3)},
                            std::make_unique<PriorityScheduler>(c), noCost());
    EXPECT_EQ(runSlices(r), (std::vector<Slice>{{"P1", 0, 2}, {"P2", 2, 4}, {"P1", 4, 7}, {"P3", 7, 9}}));
    EXPECT_EQ(byName(r, "P1").preemptions, 1u);
}

TEST(Priority, AgingReordersStarvingProcess) {
    // P1(0,12,p0) runs first. P2(0,1,p4) and P3(1,1,p2) wait.
    // Without aging: P3 (p2) before P2 (p4).
    // Aging every 5 ticks by 2: t=5 P2 4->2 (P3 has waited only 4);
    // t=10 P2 2->0, P3 2->0; tie -> P2 entered the queue first -> P2 12-13, P3 13-14.
    const std::vector<ProcessSpec> w{proc("P1", 0, {12}, 0), proc("P2", 0, {1}, 4), proc("P3", 1, {1}, 2)};
    const auto plain = simulate(w, std::make_unique<PriorityScheduler>(PriorityScheduler::Config{}), noCost());
    EXPECT_EQ(runSlices(plain), (std::vector<Slice>{{"P1", 0, 12}, {"P3", 12, 13}, {"P2", 13, 14}}));

    PriorityScheduler::Config c;
    c.agingInterval = 5;
    c.agingStep = 2;
    c.agingLimit = 0;
    const auto aged = simulate(w, std::make_unique<PriorityScheduler>(c), noCost());
    EXPECT_EQ(runSlices(aged), (std::vector<Slice>{{"P1", 0, 12}, {"P2", 12, 13}, {"P3", 13, 14}}));
    int changes = 0;
    for (const auto& e : aged.log) changes += e.kind == LogEntry::Kind::PriorityChange;
    EXPECT_EQ(changes, 3);
}

TEST(Priority, StarvationIsFlagged) {
    // Low-priority L waits behind a stream of high-priority work.
    EngineConfig cfg = noCost();
    cfg.starvationThreshold = 10;
    PriorityScheduler::Config c;
    c.preemptive = true;
    const auto r = simulate({proc("L", 0, {2}, 9), proc("H1", 0, {6}, 1), proc("H2", 5, {6}, 1),
                             proc("H3", 11, {6}, 1)},
                            std::make_unique<PriorityScheduler>(c), cfg);
    EXPECT_TRUE(byName(r, "L").starved);        // waited 0..18
    EXPECT_EQ(byName(r, "L").maxReadyWait, 18);
    EXPECT_FALSE(byName(r, "H1").starved);
    EXPECT_EQ(r.summary.starved, 1u);
}
