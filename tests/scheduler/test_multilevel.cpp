// Hand-computed schedules for Multilevel Queue and MLFQ (Phase 6).

#include <gtest/gtest.h>

#include "scheduler/fcfs.hpp"
#include "scheduler/mlfq.hpp"
#include "scheduler/multilevel_queue.hpp"
#include "scheduler/priority.hpp"
#include "scheduler/round_robin.hpp"
#include "test_util.hpp"

using namespace sched;
using namespace sched::test;

namespace {

std::unique_ptr<MultilevelQueueScheduler> threeQueues(bool preemptBetween) {
    std::vector<MultilevelQueueScheduler::Queue> q;
    q.push_back({"system", {"system"}, std::make_unique<RoundRobinScheduler>(2)});
    q.push_back({"interactive", {"interactive"}, std::make_unique<RoundRobinScheduler>(4)});
    q.push_back({"batch", {"batch"}, std::make_unique<FcfsScheduler>()});
    return std::make_unique<MultilevelQueueScheduler>(std::move(q),
                                                      MultilevelQueueScheduler::Config{preemptBetween, {}});
}

std::vector<ProcessSpec> mlqWorkload() {
    return {proc("B1", 0, {6}, 0, "batch"), proc("I1", 1, {3}, 0, "interactive"),
            proc("S1", 2, {2}, 0, "system")};
}

}  // namespace

TEST(MultilevelQueue, HigherQueuesPreemptLowerOnes) {
    // B1 0-1 (I1 arrives, preempts), I1 1-2 (S1 arrives, preempts), S1 2-4,
    // I1 4-6, B1 6-11
    const auto r = simulate(mlqWorkload(), threeQueues(true));
    EXPECT_EQ(runSlices(r), (std::vector<Slice>{{"B1", 0, 1}, {"I1", 1, 2}, {"S1", 2, 4}, {"I1", 4, 6},
                                                {"B1", 6, 11}}));
    EXPECT_EQ(byName(r, "B1").preemptions, 1u);
    EXPECT_EQ(byName(r, "I1").preemptions, 1u);
}

TEST(MultilevelQueue, WithoutPreemptionQueuesStillOrderTheReadySet) {
    // B1 runs to completion 0-6; then S1 (system) 6-8 before I1 8-11
    const auto r = simulate(mlqWorkload(), threeQueues(false));
    EXPECT_EQ(runSlices(r), (std::vector<Slice>{{"B1", 0, 6}, {"S1", 6, 8}, {"I1", 8, 11}}));
}

TEST(MultilevelQueue, UnknownCategoryGoesToDefaultQueue) {
    auto mlq = threeQueues(true);
    EXPECT_EQ(mlq->queueFor("system"), 0u);
    EXPECT_EQ(mlq->queueFor("something-else"), 2u);
}

TEST(MultilevelQueue, RejectsBadConfig) {
    std::vector<MultilevelQueueScheduler::Queue> dup;
    dup.push_back({"a", {"x"}, std::make_unique<FcfsScheduler>()});
    dup.push_back({"b", {"x"}, std::make_unique<FcfsScheduler>()});
    EXPECT_THROW(MultilevelQueueScheduler(std::move(dup), {}), InvalidOperation);
    EXPECT_THROW(MultilevelQueueScheduler({}, {}), InvalidOperation);
}

TEST(MultilevelQueue, ChildAgingStillWorks) {
    // One queue using priority-with-aging: same expectation as the plain
    // Priority aging test, proving MLQ forwards timers to its children.
    PriorityScheduler::Config c;
    c.agingInterval = 5;
    c.agingStep = 2;
    std::vector<MultilevelQueueScheduler::Queue> q;
    q.push_back({"all", {"default"}, std::make_unique<PriorityScheduler>(c)});
    const auto r = simulate({proc("P1", 0, {12}, 0), proc("P2", 0, {1}, 4), proc("P3", 1, {1}, 2)},
                            std::make_unique<MultilevelQueueScheduler>(std::move(q),
                                                                       MultilevelQueueScheduler::Config{}));
    EXPECT_EQ(runSlices(r), (std::vector<Slice>{{"P1", 0, 12}, {"P2", 12, 13}, {"P3", 13, 14}}));
}

TEST(Mlfq, LongJobSinksThroughLevelsWithoutSplitting) {
    // q = 2 / 4 / FCFS. Alone, A's slice is renewed at each expiry while it is
    // demoted: one continuous run 0-10 and two renewals.
    auto policy = std::make_unique<MlfqScheduler>(MlfqScheduler::Config{{2, 4}, true, 0, 0});
    const auto r = simulate({proc("A", 0, {10})}, std::move(policy));
    EXPECT_EQ(runSlices(r), (std::vector<Slice>{{"A", 0, 10}}));
    int renewals = 0;
    for (const auto& e : r.log) renewals += e.kind == LogEntry::Kind::SliceRenewed;
    EXPECT_EQ(renewals, 2);
}

TEST(Mlfq, NewArrivalPreemptsDemotedJob) {
    // A 0-2 at L0, demoted to L1 (slice 4). B arrives at 3 at L0 and preempts
    // A (used 1 of 4). B 3-5. A resumes with 3 left of its allotment: 5-8,
    // then sinks to FCFS and finishes 8-12.
    auto policy = std::make_unique<MlfqScheduler>(MlfqScheduler::Config{{2, 4}, true, 0, 0});
    const auto r = simulate({proc("A", 0, {10}), proc("B", 3, {2})}, std::move(policy));
    EXPECT_EQ(runSlices(r), (std::vector<Slice>{{"A", 0, 3}, {"B", 3, 5}, {"A", 5, 12}}));
    EXPECT_EQ(byName(r, "A").preemptions, 1u);
}

TEST(Mlfq, AllotmentIsCountedAcrossIoBursts) {
    // I: CPU1 IO2 CPU1 IO2 CPU1, C: CPU8, q = 2 / 4 / FCFS.
    // I 0-1 (L0, used 1) blocks; C 1-3 uses its L0 allotment -> L1, and at
    // t=3 I is back, so C is requeued. I 3-4 uses its 2nd tick at L0 -> L1
    // (no gaming by blocking just before the quantum ends). C 4-8 at L1
    // (I returns at 6, same level: no preemption). C sinks to FCFS; I 8-9;
    // C 9-11.
    auto policy = std::make_unique<MlfqScheduler>(MlfqScheduler::Config{{2, 4}, true, 0, 0});
    const auto r = simulate({proc("I", 0, {1, 2, 1, 2, 1}), proc("C", 0, {8})}, std::move(policy));
    EXPECT_EQ(runSlices(r), (std::vector<Slice>{{"I", 0, 1}, {"C", 1, 3}, {"I", 3, 4}, {"C", 4, 8},
                                                {"I", 8, 9}, {"C", 9, 11}}));
}

TEST(Mlfq, AgingPromotesWaitingProcess) {
    // q = 2 / FCFS. A(4) is demoted at t=2; B, C, D (2 ticks each) keep L0 busy.
    //  no aging:   A waits at L1, runs 8-9, is preempted by E (L0) at 9, ends 11-12
    //  aging = 6:  A is promoted to L0 at t=8 and is not preempted by E: 8-10
    const std::vector<ProcessSpec> w{proc("A", 0, {4}), proc("B", 1, {2}), proc("C", 3, {2}),
                                     proc("D", 5, {2}), proc("E", 9, {2})};
    const auto plain = simulate(w, std::make_unique<MlfqScheduler>(MlfqScheduler::Config{{2}, true, 0, 0}));
    EXPECT_EQ(runSlices(plain), (std::vector<Slice>{{"A", 0, 2}, {"B", 2, 4}, {"C", 4, 6}, {"D", 6, 8},
                                                    {"A", 8, 9}, {"E", 9, 11}, {"A", 11, 12}}));
    const auto aged = simulate(w, std::make_unique<MlfqScheduler>(MlfqScheduler::Config{{2}, true, 0, 6}));
    EXPECT_EQ(runSlices(aged), (std::vector<Slice>{{"A", 0, 2}, {"B", 2, 4}, {"C", 4, 6}, {"D", 6, 8},
                                                   {"A", 8, 10}, {"E", 10, 12}}));
}

TEST(Mlfq, BoostAndAgingUnit) {
    MlfqScheduler m(MlfqScheduler::Config{{2, 4}, true, 10, 0});
    ProcessView a{1, 0, 0, 0, 10, 10, 10, 0, "default"};
    ProcessView b{2, 0, 0, 0, 10, 10, 10, 0, "default"};
    m.enqueue(a, ReadyReason::Arrival, 0);
    m.enqueue(b, ReadyReason::Arrival, 0);
    ASSERT_EQ(m.pickNext(0, 0), 1);
    m.onDispatched(a, 0, 0);
    m.onSliceExpired(a, 2);
    m.enqueue(a, ReadyReason::SliceExpired, 2);
    EXPECT_EQ(m.levelOf(1), 1u);
    EXPECT_EQ(m.readyOrder(), (std::vector<Pid>{2, 1}));
    EXPECT_EQ(m.nextTimer(2), 10);
    m.onTimer(10);
    EXPECT_EQ(m.levelOf(1), 0u);
    EXPECT_EQ(m.boosts(), 1u);
    EXPECT_EQ(m.readyOrder(), (std::vector<Pid>{2, 1}));  // relative order kept

    MlfqScheduler aging(MlfqScheduler::Config{{2}, true, 0, 5});
    aging.enqueue(a, ReadyReason::Arrival, 0);
    ASSERT_EQ(aging.pickNext(0, 0), 1);
    aging.onDispatched(a, 0, 0);
    aging.onSliceExpired(a, 2);
    aging.enqueue(a, ReadyReason::SliceExpired, 2);
    EXPECT_EQ(aging.levelOf(1), 1u);
    EXPECT_EQ(aging.nextTimer(2), 7);
    aging.onTimer(7);
    EXPECT_EQ(aging.levelOf(1), 0u);
    EXPECT_EQ(aging.promotions(), 1u);
    EXPECT_FALSE(aging.nextTimer(7).has_value());
}

TEST(Mlfq, BoostPreventsStarvationOfDemotedJob) {
    // A long job sinks to the bottom while short jobs keep arriving at L0.
    // Without boost it waits until they are all gone; with boost it gets
    // the CPU much earlier.
    std::vector<ProcessSpec> w{proc("Long", 0, {20})};
    for (int i = 0; i < 12; ++i) w.push_back(proc("S" + std::to_string(i), 2 + 2 * i, {2}));
    EngineConfig cfg;
    const auto plain = simulate(w, std::make_unique<MlfqScheduler>(MlfqScheduler::Config{{2}, true, 0, 0}), cfg);
    const auto boosted = simulate(w, std::make_unique<MlfqScheduler>(MlfqScheduler::Config{{2}, true, 8, 0}), cfg);
    EXPECT_LT(byName(boosted, "Long").maxReadyWait, byName(plain, "Long").maxReadyWait);
}

TEST(Mlfq, RejectsBadConfig) {
    EXPECT_THROW(MlfqScheduler(MlfqScheduler::Config{{}, true, 0, 0}), InvalidOperation);
    EXPECT_THROW(MlfqScheduler(MlfqScheduler::Config{{2, 0}, true, 0, 0}), InvalidOperation);
}

class MultilevelRandom : public ::testing::TestWithParam<std::uint32_t> {};

TEST_P(MultilevelRandom, InvariantsHold) {
    const auto w = randomWorkload(GetParam(), 50);
    for (int cores : {1, 3}) {
        for (SimTime cost : {0, 2}) {
            EngineConfig c;
            c.cores = cores;
            c.contextSwitchCost = cost;
            std::vector<std::unique_ptr<IScheduler>> pols;
            pols.push_back(std::make_unique<MlfqScheduler>(MlfqScheduler::Config{{2, 4, 8}, true, 30, 12}));
            pols.push_back(std::make_unique<MlfqScheduler>(MlfqScheduler::Config{{3, 6}, false, 0, 0}));
            pols.push_back(threeQueues(true));
            pols.push_back(threeQueues(false));
            for (auto& p : pols) {
                const auto r = simulate(w, std::move(p), c);
                SimTime cpu = 0, busy = 0;
                for (const auto& pr : r.processes) {
                    cpu += pr.totalCpu;
                    EXPECT_EQ(pr.waiting, pr.readyTime) << r.algorithm;
                }
                for (const auto& cr : r.coreStats) busy += cr.busy;
                EXPECT_EQ(cpu, busy) << r.algorithm;
            }
        }
    }
}

INSTANTIATE_TEST_SUITE_P(Seeds, MultilevelRandom, ::testing::Values(3u, 99u, 2024u));
