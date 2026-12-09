// Concurrency tests for ProcessManager. These check invariants under real
// parallel access (and are meant to be run under ThreadSanitizer too); they
// do not assert any particular interleaving.

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <barrier>
#include <set>
#include <thread>
#include <vector>

#include "process/process_manager.hpp"

using namespace sched;
using S = ProcessState;

namespace {

ProcessSpec spec(std::string name) {
    return ProcessSpec{std::move(name), 0, 0, BurstSequence::cpuOnly(4), 0, std::nullopt, "default"};
}

constexpr int kThreads = 8;
constexpr int kPerThread = 500;

}  // namespace

TEST(ProcessManagerConcurrency, ConcurrentCreatesYieldUniqueContiguousPids) {
    ProcessManager pm;
    std::vector<std::vector<Pid>> perThread(kThreads);
    std::barrier start(kThreads);
    {
        std::vector<std::jthread> threads;
        for (int t = 0; t < kThreads; ++t) {
            threads.emplace_back([&, t] {
                start.arrive_and_wait();
                for (int i = 0; i < kPerThread; ++i) {
                    perThread[static_cast<std::size_t>(t)].push_back(
                        pm.create(spec("T" + std::to_string(t))));
                }
            });
        }
    }
    std::set<Pid> all;
    for (const auto& v : perThread) {
        EXPECT_TRUE(std::is_sorted(v.begin(), v.end()));  // each thread sees increasing PIDs
        all.insert(v.begin(), v.end());
    }
    constexpr auto total = static_cast<std::size_t>(kThreads * kPerThread);
    EXPECT_EQ(all.size(), total);                 // no duplicates
    EXPECT_EQ(*all.begin(), 1);                   // contiguous 1..N
    EXPECT_EQ(*all.rbegin(), static_cast<Pid>(total));
    EXPECT_EQ(pm.size(), total);
    EXPECT_EQ(pm.createdCount(), total);
}

// Each worker drives its own processes through a whole life cycle while
// reader threads continuously take snapshots. Afterwards every process must be
// TERMINATED and the active count must be back to zero.
TEST(ProcessManagerConcurrency, ParallelLifecyclesWithConcurrentReaders) {
    ProcessManager pm;
    constexpr int kProcs = 200;
    std::vector<Pid> pids;
    for (int i = 0; i < kThreads * kProcs; ++i) pids.push_back(pm.create(spec("P")));

    std::atomic<bool> done{false};
    std::atomic<std::uint64_t> observations{0};
    std::vector<std::jthread> readers;
    for (int r = 0; r < 2; ++r) {
        readers.emplace_back([&] {
            while (!done.load(std::memory_order_acquire)) {
                const auto snap = pm.snapshotAll();
                // Invariant visible to readers: active count never exceeds table size.
                EXPECT_LE(pm.activeCount(), snap.size());
                for (const auto& p : snap) {
                    // A RUNNING process always has a core; others never do.
                    EXPECT_EQ(p.state() == S::Running, p.assignedCore().has_value());
                }
                observations.fetch_add(1, std::memory_order_relaxed);
            }
        });
    }
    {
        std::vector<std::jthread> workers;
        for (int t = 0; t < kThreads; ++t) {
            workers.emplace_back([&, t] {
                for (int i = 0; i < kProcs; ++i) {
                    const Pid p = pids[static_cast<std::size_t>(t * kProcs + i)];
                    ASSERT_TRUE(pm.admit(p, 0));
                    pm.transition(p, S::Running, 1, CoreId{t});
                    pm.modify(p, [](ProcessControlBlock& pcb) { pcb.runFor(4); });
                    pm.transition(p, S::Terminated, 5);
                }
            });
        }
    }
    done.store(true, std::memory_order_release);
    readers.clear();  // join

    EXPECT_EQ(pm.activeCount(), 0u);
    EXPECT_EQ(pm.pidsInState(S::Terminated).size(), pids.size());
    EXPECT_EQ(pm.terminatedCount(), pids.size());
    EXPECT_GT(observations.load(), 0u);
}

// Many threads race to admit into a limited multiprogramming slot pool:
// exactly `limit` admissions may succeed.
TEST(ProcessManagerConcurrency, AdmissionLimitHoldsUnderContention) {
    constexpr std::size_t kLimit = 37;
    ProcessManager pm(ProcessManager::Config{kLimit});
    std::vector<Pid> pids;
    for (int i = 0; i < kThreads * 50; ++i) pids.push_back(pm.create(spec("P")));

    std::atomic<std::size_t> admitted{0};
    std::barrier start(kThreads);
    {
        std::vector<std::jthread> threads;
        for (int t = 0; t < kThreads; ++t) {
            threads.emplace_back([&, t] {
                start.arrive_and_wait();
                for (int i = 0; i < 50; ++i) {
                    if (pm.admit(pids[static_cast<std::size_t>(t * 50 + i)], 0)) {
                        admitted.fetch_add(1, std::memory_order_relaxed);
                    }
                }
            });
        }
    }
    EXPECT_EQ(admitted.load(), kLimit);
    EXPECT_EQ(pm.activeCount(), kLimit);
    EXPECT_EQ(pm.pidsInState(S::Ready).size(), kLimit);
}
