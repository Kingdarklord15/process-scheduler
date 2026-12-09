#include <gtest/gtest.h>

#include "common/errors.hpp"
#include "process/process_manager.hpp"

using namespace sched;
using S = ProcessState;

namespace {

ProcessSpec spec(std::string name, SimTime arrival = 0, std::optional<Pid> parent = std::nullopt,
                 SimTime burst = 5) {
    return ProcessSpec{std::move(name), arrival, 0, BurstSequence::cpuOnly(burst), 0, parent, "default"};
}

}  // namespace

TEST(ProcessManager, AssignsSequentialPidsStartingAtOne) {
    ProcessManager pm;
    EXPECT_EQ(pm.create(spec("A")), 1);
    EXPECT_EQ(pm.create(spec("B")), 2);
    EXPECT_EQ(pm.create(spec("C")), 3);
    EXPECT_EQ(pm.size(), 3u);
    EXPECT_EQ(pm.createdCount(), 3u);
    EXPECT_EQ(pm.stateOf(2), S::New);
    EXPECT_EQ(pm.snapshot(2).name(), "B");
}

TEST(ProcessManager, FailedCreateDoesNotConsumePidOrChangeTable) {
    ProcessManager pm;
    EXPECT_THROW(pm.create(spec("")), InvalidProcessSpec);
    EXPECT_THROW(pm.create(spec("orphan", 0, Pid{99})), ProcessNotFound);
    EXPECT_EQ(pm.size(), 0u);
    EXPECT_EQ(pm.create(spec("A")), 1);
}

TEST(ProcessManager, UnknownPidThrows) {
    ProcessManager pm;
    EXPECT_THROW((void)pm.snapshot(1), ProcessNotFound);
    EXPECT_THROW(pm.admit(1, 0), ProcessNotFound);
    EXPECT_THROW(pm.terminate(1, 0), ProcessNotFound);
    EXPECT_FALSE(pm.contains(1));
}

TEST(ProcessManager, AdmissionRespectsArrivalTime) {
    ProcessManager pm;
    const Pid p = pm.create(spec("A", 10));
    EXPECT_THROW(pm.admit(p, 9), TimeOrderViolation);
    EXPECT_TRUE(pm.admit(p, 10));
    EXPECT_EQ(pm.stateOf(p), S::Ready);
    EXPECT_THROW(pm.admit(p, 11), InvalidStateTransition);  // already admitted
}

TEST(ProcessManager, NewToReadyMustGoThroughAdmit) {
    ProcessManager pm;
    const Pid p = pm.create(spec("A"));
    EXPECT_THROW(pm.transition(p, S::Ready, 0), InvalidOperation);
}

TEST(ProcessManager, MultiprogrammingLimit) {
    ProcessManager pm(ProcessManager::Config{2});
    const Pid a = pm.create(spec("A"));
    const Pid b = pm.create(spec("B"));
    const Pid c = pm.create(spec("C"));
    EXPECT_TRUE(pm.admit(a, 0));
    EXPECT_TRUE(pm.admit(b, 0));
    EXPECT_FALSE(pm.admit(c, 0));  // limit reached, stays NEW
    EXPECT_EQ(pm.stateOf(c), S::New);
    EXPECT_EQ(pm.activeCount(), 2u);

    // A runs to completion; its slot frees up.
    pm.transition(a, S::Running, 0, CoreId{0});
    pm.modify(a, [](ProcessControlBlock& p) { p.runFor(5); });
    pm.transition(a, S::Terminated, 5);
    EXPECT_EQ(pm.activeCount(), 1u);
    EXPECT_TRUE(pm.admit(c, 5));
    EXPECT_EQ(pm.activeCount(), 2u);
}

TEST(ProcessManager, ZeroLimitIsRejected) {
    EXPECT_THROW(ProcessManager(ProcessManager::Config{0}), InvalidOperation);
}

TEST(ProcessManager, ParentChildLinks) {
    ProcessManager pm;
    const Pid parent = pm.create(spec("init"));
    const Pid c1 = pm.create(spec("c1", 0, parent));
    const Pid c2 = pm.create(spec("c2", 0, parent));
    const auto snap = pm.snapshot(parent);
    EXPECT_EQ(snap.children(), (std::set<Pid>{c1, c2}));
    EXPECT_EQ(pm.snapshot(c1).parentPid(), parent);
}

TEST(ProcessManager, TerminatedParentCannotFork) {
    ProcessManager pm;
    const Pid p = pm.create(spec("P"));
    pm.terminate(p, 0);
    EXPECT_THROW(pm.create(spec("child", 0, p)), InvalidOperation);
}

// Tree: 1 has children 2 and 3; 2 has child 4.
TEST(ProcessManager, CascadeKillsSubtreeDeepestFirst) {
    ProcessManager pm;
    const Pid p1 = pm.create(spec("p1"));
    const Pid p2 = pm.create(spec("p2", 0, p1));
    const Pid p3 = pm.create(spec("p3", 0, p1));
    const Pid p4 = pm.create(spec("p4", 0, p2));
    for (Pid p : {p1, p2, p3, p4}) ASSERT_TRUE(pm.admit(p, 0));

    const auto killed = pm.terminate(p1, 3, ChildPolicy::Cascade);
    EXPECT_EQ(killed, (std::vector<Pid>{p4, p2, p3, p1}));
    for (Pid p : {p1, p2, p3, p4}) {
        EXPECT_EQ(pm.stateOf(p), S::Terminated);
        EXPECT_TRUE(pm.snapshot(p).wasKilled());
    }
    EXPECT_EQ(pm.activeCount(), 0u);
    EXPECT_EQ(pm.terminatedCount(), 4u);
}

TEST(ProcessManager, CascadeSkipsAlreadyTerminatedDescendants) {
    ProcessManager pm;
    const Pid p1 = pm.create(spec("p1"));
    const Pid p2 = pm.create(spec("p2", 0, p1));
    const Pid p3 = pm.create(spec("p3", 0, p1));
    pm.terminate(p2, 1);  // p2 exits first and leaves its parent's child set
    EXPECT_EQ(pm.snapshot(p1).children(), (std::set<Pid>{p3}));
    EXPECT_EQ(pm.terminate(p1, 2), (std::vector<Pid>{p3, p1}));
}

TEST(ProcessManager, OrphanPolicyDetachesChildren) {
    ProcessManager pm;
    const Pid p1 = pm.create(spec("p1"));
    const Pid p2 = pm.create(spec("p2", 0, p1));
    ASSERT_TRUE(pm.admit(p1, 0));
    ASSERT_TRUE(pm.admit(p2, 0));
    EXPECT_EQ(pm.terminate(p1, 1, ChildPolicy::Orphan), (std::vector<Pid>{p1}));
    EXPECT_EQ(pm.stateOf(p2), S::Ready);
    EXPECT_FALSE(pm.snapshot(p2).parentPid().has_value());
    EXPECT_TRUE(pm.snapshot(p1).children().empty());
    EXPECT_EQ(pm.activeCount(), 1u);
}

TEST(ProcessManager, TerminateTwiceThrows) {
    ProcessManager pm;
    const Pid p = pm.create(spec("P"));
    pm.terminate(p, 0);
    EXPECT_THROW(pm.terminate(p, 1), InvalidStateTransition);
}

TEST(ProcessManager, TerminateIsAllOrNothingOnTimeViolation) {
    ProcessManager pm;
    const Pid p1 = pm.create(spec("p1"));
    const Pid p2 = pm.create(spec("p2", 0, p1));
    ASSERT_TRUE(pm.admit(p1, 0));
    ASSERT_TRUE(pm.admit(p2, 0));
    pm.transition(p2, S::Running, 10, CoreId{0});
    EXPECT_THROW(pm.terminate(p1, 5), TimeOrderViolation);  // p2's last event is t=10
    EXPECT_EQ(pm.stateOf(p1), S::Ready);                     // nothing was killed
    EXPECT_EQ(pm.stateOf(p2), S::Running);
}

TEST(ProcessManager, ModifyKeepsActiveCountConsistentWhenFnThrows) {
    ProcessManager pm;
    const Pid p = pm.create(spec("P"));
    ASSERT_TRUE(pm.admit(p, 0));
    EXPECT_THROW(pm.modify(p,
                           [](ProcessControlBlock& pcb) {
                               pcb.kill(1);
                               throw std::runtime_error("boom");
                           }),
                 std::runtime_error);
    EXPECT_EQ(pm.stateOf(p), S::Terminated);
    EXPECT_EQ(pm.activeCount(), 0u);
}

TEST(ProcessManager, QueriesAreOrderedByPid) {
    ProcessManager pm;
    for (int i = 0; i < 5; ++i) pm.create(spec("P" + std::to_string(i)));
    ASSERT_TRUE(pm.admit(4, 0));
    ASSERT_TRUE(pm.admit(2, 0));
    EXPECT_EQ(pm.pidsInState(S::Ready), (std::vector<Pid>{2, 4}));
    EXPECT_EQ(pm.pidsInState(S::New), (std::vector<Pid>{1, 3, 5}));
    const auto all = pm.snapshotAll();
    ASSERT_EQ(all.size(), 5u);
    for (std::size_t i = 0; i < all.size(); ++i) EXPECT_EQ(all[i].pid(), static_cast<Pid>(i + 1));
}

TEST(ProcessManager, SnapshotIsACopy) {
    ProcessManager pm;
    const Pid p = pm.create(spec("P"));
    auto snap = pm.snapshot(p);
    snap.setEffectivePriority(99);
    EXPECT_EQ(pm.snapshot(p).effectivePriority(), 0);
}
