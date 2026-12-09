// Phase 8: resource manager, Banker's algorithm and deadlock detection on
// textbook examples (Silberschatz et al., "Operating System Concepts", ch. 8).

#include <gtest/gtest.h>

#include "common/errors.hpp"
#include "memory/memory_manager.hpp"
#include "resources/deadlock.hpp"
#include "resources/resource_manager.hpp"

using namespace sched;

namespace {

// Banker's example: A=10, B=5, C=7; processes P0..P4.
const std::map<Pid, ResourceVector> kMax{
    {0, {7, 5, 3}}, {1, {3, 2, 2}}, {2, {9, 0, 2}}, {3, {2, 2, 2}}, {4, {4, 3, 3}}};
const std::map<Pid, ResourceVector> kAlloc{
    {0, {0, 1, 0}}, {1, {2, 0, 0}}, {2, {3, 0, 2}}, {3, {2, 1, 1}}, {4, {0, 0, 2}}};

ResourceState bankerState() {
    ResourceState s;
    s.names = {"A", "B", "C"};
    s.total = {10, 5, 7};
    s.available = {3, 3, 2};
    s.allocation = kAlloc;
    s.maximum = kMax;
    return s;
}

}  // namespace

TEST(Banker, TextbookStateIsSafe) {
    const auto r = bankersSafety({3, 3, 2}, kMax, kAlloc);
    EXPECT_TRUE(r.safe);
    // Lowest eligible PID first: P1 (need 1,2,2), P3 (0,1,1), P0 (7,4,3), P2, P4.
    EXPECT_EQ(r.sequence, (std::vector<Pid>{1, 3, 0, 2, 4}));
    EXPECT_TRUE(r.stuck.empty());
}

TEST(Banker, TextbookRequests) {
    auto s = bankerState();
    // P1 requests (1,0,2): safe -> granted in the textbook.
    EXPECT_TRUE(bankersRequestIsSafe(s, 1, {1, 0, 2}));
    s.available = {2, 3, 0};
    s.allocation[1] = {3, 0, 2};
    // Then P4 (3,3,0): not available. P0 (0,2,0): available but unsafe.
    EXPECT_FALSE(bankersRequestIsSafe(s, 4, {3, 3, 0}));
    EXPECT_FALSE(bankersRequestIsSafe(s, 0, {0, 2, 0}));
}

TEST(Banker, UnsafeStateReportsStuckProcesses) {
    const auto r = bankersSafety({0, 0, 0}, {{1, {1, 1, 0}}, {2, {1, 1, 0}}}, {{1, {1, 0, 0}}, {2, {0, 1, 0}}});
    EXPECT_FALSE(r.safe);
    EXPECT_EQ(r.stuck, (std::vector<Pid>{1, 2}));
}

TEST(Detection, TextbookNoDeadlockThenDeadlock) {
    ResourceState s;
    s.names = {"A", "B", "C"};
    s.total = {7, 2, 6};
    s.available = {0, 0, 0};
    s.allocation = {{0, {0, 1, 0}}, {1, {2, 0, 0}}, {2, {3, 0, 3}}, {3, {2, 1, 1}}, {4, {0, 0, 2}}};
    s.request = {{1, {2, 0, 2}}, {3, {1, 0, 0}}, {4, {0, 0, 2}}};
    EXPECT_FALSE(detectDeadlock(s).deadlocked);  // <P0, P2, P3, P1, P4> works
    s.request[2] = {0, 0, 1};                     // P2 asks for one more C
    const auto d = detectDeadlock(s);
    EXPECT_TRUE(d.deadlocked);
    EXPECT_EQ(d.processes, (std::vector<Pid>{1, 2, 3, 4}));  // P0 can still finish
    EXPECT_FALSE(d.cycles.empty());
}

TEST(Detection, TwoProcessCircularWait) {
    ResourceManager rm;
    const auto r1 = rm.addType("R1", 1);
    const auto r2 = rm.addType("R2", 1);
    EXPECT_EQ(rm.request(1, r1, 1), ResourceManager::Outcome::Granted);
    EXPECT_EQ(rm.request(2, r2, 1), ResourceManager::Outcome::Granted);
    EXPECT_EQ(rm.request(1, r2, 1), ResourceManager::Outcome::Waiting);
    EXPECT_FALSE(detectDeadlock(rm.snapshot()).deadlocked);  // P2 can still finish
    EXPECT_EQ(rm.request(2, r1, 1), ResourceManager::Outcome::Waiting);
    const auto d = detectDeadlock(rm.snapshot());
    ASSERT_TRUE(d.deadlocked);
    EXPECT_EQ(d.processes, (std::vector<Pid>{1, 2}));
    EXPECT_EQ(d.cycles, (std::vector<std::vector<Pid>>{{1, 2}}));
    const auto wfg = waitForGraph(rm.snapshot());
    EXPECT_EQ(wfg.at(1), (std::vector<Pid>{2}));
    EXPECT_EQ(wfg.at(2), (std::vector<Pid>{1}));
    const std::string dot = resourceGraphDot(rm.snapshot());
    EXPECT_NE(dot.find("R0 -> P1"), std::string::npos);
    EXPECT_NE(dot.find("P1 -> R1"), std::string::npos);
}

TEST(Detection, FindsEveryIndependentCycle) {
    // 1->2->1 and 3->4->5->3, plus a tail 6->1
    const std::map<Pid, std::vector<Pid>> g{{1, {2}}, {2, {1}}, {3, {4}}, {4, {5}}, {5, {3}}, {6, {1}}};
    EXPECT_EQ(findCycles(g), (std::vector<std::vector<Pid>>{{1, 2}, {3, 4, 5}}));
}

TEST(ResourceManager, WaitersAreGrantedOnRelease) {
    ResourceManager rm;
    const auto r = rm.addType("disk", 2);
    EXPECT_EQ(rm.request(1, r, 2), ResourceManager::Outcome::Granted);
    EXPECT_EQ(rm.request(2, r, 1), ResourceManager::Outcome::Waiting);
    EXPECT_EQ(rm.request(3, r, 2), ResourceManager::Outcome::Waiting);
    EXPECT_EQ(rm.release(1, r, 1), (std::vector<Pid>{2}));  // P3 still cannot fit
    EXPECT_EQ(rm.releaseAll(1), (std::vector<Pid>{}));      // 1 free, P3 needs 2
    EXPECT_EQ(rm.releaseAll(2), (std::vector<Pid>{3}));
    EXPECT_EQ(rm.available(), (ResourceVector{0}));
    EXPECT_EQ(rm.holdersOf(r), (std::vector<Pid>{3}));
}

TEST(ResourceManager, RejectsImpossibleRequests) {
    ResourceManager rm;
    const auto r = rm.addType("tape", 1);
    EXPECT_THROW(rm.request(1, r, 2), InvalidOperation);
    EXPECT_THROW(rm.request(1, 7, 1), InvalidOperation);
    EXPECT_THROW(rm.release(1, r, 1), InvalidOperation);
    EXPECT_EQ(rm.request(1, r, 1), ResourceManager::Outcome::Granted);
    EXPECT_EQ(rm.request(2, r, 1), ResourceManager::Outcome::Waiting);
    EXPECT_THROW(rm.request(2, r, 1), InvalidOperation);  // already waiting
    EXPECT_THROW(rm.addType("x", 0), InvalidOperation);
}

TEST(ResourceManager, BankerMakesSafeRequestsWait) {
    ResourceManager rm;
    const auto r1 = rm.addType("R1", 1);
    const auto r2 = rm.addType("R2", 1);
    rm.setAvoidance(ResourceManager::Avoidance::Banker);
    rm.declareMax(1, {1, 1});
    rm.declareMax(2, {1, 1});
    EXPECT_EQ(rm.request(1, r1, 1), ResourceManager::Outcome::Granted);
    // R2 is free, but granting it to P2 would make the state unsafe.
    EXPECT_EQ(rm.request(2, r2, 1), ResourceManager::Outcome::Waiting);
    EXPECT_EQ(rm.request(1, r2, 1), ResourceManager::Outcome::Granted);
    EXPECT_EQ(rm.releaseAll(1), (std::vector<Pid>{2}));
    EXPECT_THROW(rm.request(3, r1, 1), InvalidOperation);  // no claim declared
}

TEST(ResourceManager, PreemptAllMakesVictimReacquireEverything) {
    ResourceManager rm;
    const auto r1 = rm.addType("R1", 1);
    const auto r2 = rm.addType("R2", 1);
    rm.request(1, r1, 1);
    rm.request(2, r2, 1);
    rm.request(1, r2, 1);
    rm.request(2, r1, 1);
    EXPECT_EQ(rm.preemptAll(2), (std::vector<Pid>{1}));  // P1 gets R2
    EXPECT_EQ(rm.pendingRequestOf(2), (ResourceVector{1, 1}));
    EXPECT_FALSE(detectDeadlock(rm.snapshot()).deadlocked);
    EXPECT_EQ(rm.releaseAll(1), (std::vector<Pid>{2}));
    EXPECT_EQ(rm.allocationOf(2), (ResourceVector{1, 1}));
}

TEST(MemoryManager, CapacityAccounting) {
    MemoryManager m(100);
    EXPECT_TRUE(m.allocate(1, 60));
    EXPECT_FALSE(m.allocate(2, 50));
    EXPECT_TRUE(m.allocate(2, 40));
    EXPECT_EQ(m.available(), 0);
    m.release(1);
    EXPECT_EQ(m.used(), 40);
    EXPECT_EQ(m.peakUsed(), 100);
    EXPECT_THROW(m.allocate(2, 1), InvalidOperation);
    MemoryManager unlimited;
    EXPECT_TRUE(unlimited.allocate(1, 1'000'000));
}
