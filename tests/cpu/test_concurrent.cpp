// Concurrent execution mode: real threads, so tests check invariants (and
// are meant to run under ThreadSanitizer), plus exact equivalence with the
// deterministic engine when there is only one worker.

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <set>
#include <thread>

#include "cpu/concurrent_executor.hpp"
#include "scheduler/round_robin.hpp"
#include "test_util.hpp"

using namespace sched;
using namespace sched::test;

TEST(CyclicBarrier, RunsCompletionOncePerGeneration) {
    constexpr int kThreads = 6, kRounds = 200;
    std::atomic<int> completions{0};
    std::atomic<int> inRound{0};
    bool consistent = true;  // only written inside the completion step
    CyclicBarrier barrier(kThreads, [&] {
        if (inRound.load() != kThreads) consistent = false;  // everyone arrived
        inRound.store(0);
        ++completions;
    });
    {
        std::vector<std::jthread> ts;
        for (int i = 0; i < kThreads; ++i) {
            ts.emplace_back([&] {
                for (int r = 0; r < kRounds; ++r) {
                    inRound.fetch_add(1);
                    barrier.arriveAndWait();
                }
            });
        }
    }
    EXPECT_EQ(completions.load(), kRounds);
    EXPECT_TRUE(consistent);
}

TEST(ConcurrentQueue, EveryItemConsumedExactlyOnce) {
    ConcurrentQueue<int> q;
    constexpr int kProducers = 4, kPer = 2000;
    std::atomic<bool> producing{true};
    std::mutex m;
    std::multiset<int> seen;
    {
        std::vector<std::jthread> consumers;
        for (int c = 0; c < 4; ++c) {
            consumers.emplace_back([&] {
                for (;;) {
                    auto v = q.waitPop([&] { return !producing.load(); });
                    if (!v) return;
                    std::lock_guard lock(m);
                    seen.insert(*v);
                }
            });
        }
        {
            std::vector<std::jthread> producers;
            for (int p = 0; p < kProducers; ++p) {
                producers.emplace_back([&, p] {
                    for (int i = 0; i < kPer; ++i) q.push(p * kPer + i);
                });
            }
        }
        // drain then stop
        while (q.size() > 0) std::this_thread::yield();
        producing.store(false);
        q.notifyAll();
    }
    ASSERT_EQ(seen.size(), static_cast<std::size_t>(kProducers * kPer));
    for (int i = 0; i < kProducers * kPer; ++i) EXPECT_EQ(seen.count(i), 1u);
}

namespace {

SimulationResult runConcurrent(const std::vector<ProcessSpec>& w, int cores, SimTime q) {
    ConcurrentExecutor ex(ConcurrentExecutor::Config{cores, q, 1'000'000});
    for (const auto& s : w) ex.addProcess(s);
    return ex.run();
}

}  // namespace

TEST(ConcurrentExecutor, SingleWorkerMatchesDeterministicEngine) {
    const auto w = randomWorkload(21, 30);
    const auto conc = runConcurrent(w, 1, 3);
    const auto det = simulate(w, std::make_unique<RoundRobinScheduler>(3));
    EXPECT_EQ(conc.gantt, det.gantt);
    EXPECT_EQ(conc.summary.makespan, det.summary.makespan);
}

TEST(ConcurrentExecutor, InvariantsWithManyWorkers) {
    for (int cores : {2, 4, 8}) {
        const auto w = randomWorkload(static_cast<std::uint32_t>(100 + cores), 80);
        const auto r = runConcurrent(w, cores, 2);
        ASSERT_EQ(r.processes.size(), w.size());
        SimTime cpu = 0, busy = 0;
        for (const auto& p : r.processes) {
            cpu += p.totalCpu;
            EXPECT_EQ(p.waiting, p.readyTime);
            EXPECT_EQ(p.turnaround, p.totalCpu + p.totalIo + p.waiting);
        }
        for (const auto& c : r.coreStats) busy += c.busy;
        EXPECT_EQ(cpu, busy);
        // At every tick a process is on at most one core.
        std::map<Pid, std::vector<GanttSlice>> perPid;
        for (const auto& g : r.gantt) perPid[g.pid].push_back(g);
        for (auto& [pid, v] : perPid) {
            std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.start < b.start; });
            for (std::size_t i = 1; i < v.size(); ++i) EXPECT_LE(v[i - 1].end, v[i].start);
        }
    }
}

TEST(ConcurrentExecutor, MoreWorkersFinishCpuBoundWorkFaster) {
    std::vector<ProcessSpec> w;
    for (int i = 0; i < 16; ++i) w.push_back(proc("P" + std::to_string(i), 0, {20}));
    const auto one = runConcurrent(w, 1, 4);
    const auto four = runConcurrent(w, 4, 4);
    EXPECT_EQ(one.summary.makespan, 320);
    EXPECT_EQ(four.summary.makespan, 80);  // perfectly divisible CPU-bound work
}

