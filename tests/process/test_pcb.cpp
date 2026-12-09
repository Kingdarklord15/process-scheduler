#include <gtest/gtest.h>

#include "common/errors.hpp"
#include "process/pcb.hpp"

using namespace sched;
using S = ProcessState;

namespace {

ProcessSpec spec(std::string name, SimTime arrival, BurstSequence bursts, Priority prio = 0) {
    return ProcessSpec{std::move(name), arrival, prio, std::move(bursts), 0, std::nullopt, "default"};
}

}  // namespace

TEST(Pcb, InitialState) {
    ProcessControlBlock p(1, spec("P1", 3, BurstSequence::alternating({5, 4, 3}), 2));
    EXPECT_EQ(p.pid(), 1);
    EXPECT_EQ(p.name(), "P1");
    EXPECT_EQ(p.state(), S::New);
    EXPECT_EQ(p.arrivalTime(), 3);
    EXPECT_EQ(p.stateEnteredAt(), 3);
    EXPECT_EQ(p.basePriority(), 2);
    EXPECT_EQ(p.effectivePriority(), 2);
    EXPECT_EQ(p.totalCpuTime(), 8);
    EXPECT_EQ(p.totalIoTime(), 4);
    EXPECT_EQ(p.remainingCpuTime(), 8);
    EXPECT_EQ(p.remainingInCurrentBurst(), 5);
    EXPECT_TRUE(p.onCpuBurst());
    EXPECT_FALSE(p.assignedCore().has_value());
    EXPECT_FALSE(p.firstRunTime().has_value());
    EXPECT_FALSE(p.turnaroundTime().has_value());
}

TEST(Pcb, RejectsInvalidSpecs) {
    EXPECT_THROW(ProcessControlBlock(0, spec("P", 0, BurstSequence::cpuOnly(1))), InvalidProcessSpec);
    EXPECT_THROW(ProcessControlBlock(1, spec("", 0, BurstSequence::cpuOnly(1))), InvalidProcessSpec);
    EXPECT_THROW(ProcessControlBlock(1, spec("P", -1, BurstSequence::cpuOnly(1))), InvalidProcessSpec);
    ProcessSpec self = spec("P", 0, BurstSequence::cpuOnly(1));
    self.parent = 1;
    EXPECT_THROW(ProcessControlBlock(1, self), InvalidProcessSpec);
    ProcessSpec mem = spec("P", 0, BurstSequence::cpuOnly(1));
    mem.memoryKb = -5;
    EXPECT_THROW(ProcessControlBlock(1, mem), InvalidProcessSpec);
}

// Full life cycle of the spec's example process P1: CPU 5, IO 4, CPU 3,
// worked out by hand:
//   t=0  arrive, admitted          READY
//   t=2  dispatched on core 0      RUNNING   (ready 0..2)
//   t=7  CPU burst done, blocks    WAITING
//   t=11 I/O done                  READY
//   t=13 dispatched on core 1      RUNNING   (ready 11..13, migration)
//   t=16 exits                     TERMINATED
TEST(Pcb, FullLifecycleAccounting) {
    ProcessControlBlock p(1, spec("P1", 0, BurstSequence::alternating({5, 4, 3})));

    p.transitionTo(S::Ready, 0);
    p.transitionTo(S::Running, 2, CoreId{0});
    EXPECT_EQ(p.assignedCore(), 0);
    EXPECT_EQ(p.firstRunTime(), 2);
    EXPECT_FALSE(p.runFor(2));
    EXPECT_EQ(p.remainingInCurrentBurst(), 3);
    EXPECT_TRUE(p.runFor(3));  // finishes the CPU burst
    EXPECT_TRUE(p.onIoBurst());
    EXPECT_EQ(p.remainingInCurrentBurst(), 4);
    EXPECT_EQ(p.remainingCpuTime(), 3);

    p.transitionTo(S::Waiting, 7);
    EXPECT_FALSE(p.assignedCore().has_value());
    p.completeIoBurst(11);
    EXPECT_TRUE(p.onCpuBurst());
    p.transitionTo(S::Ready, 11);
    p.transitionTo(S::Running, 13, CoreId{1});
    EXPECT_TRUE(p.runFor(3));
    EXPECT_TRUE(p.allBurstsComplete());
    p.transitionTo(S::Terminated, 16);

    EXPECT_EQ(p.state(), S::Terminated);
    EXPECT_FALSE(p.wasKilled());
    EXPECT_EQ(p.completionTime(), 16);
    EXPECT_EQ(p.turnaroundTime(), 16);
    EXPECT_EQ(p.responseTime(), 2);
    EXPECT_EQ(p.waitingTime(), 4);  // 16 - 8 CPU - 4 IO
    EXPECT_EQ(p.readyQueueTime(), 4);
    EXPECT_EQ(p.timeInState(S::Running), 8);
    EXPECT_EQ(p.timeInState(S::Waiting), 4);
    EXPECT_EQ(p.dispatchCount(), 2u);
    EXPECT_EQ(p.preemptionCount(), 0u);
    EXPECT_EQ(p.migrationCount(), 1u);
    EXPECT_EQ(p.cpuTimeUsed(), 8);
}

TEST(Pcb, PreemptionCountsAndKeepsFirstResponse) {
    ProcessControlBlock p(1, spec("P", 0, BurstSequence::cpuOnly(10)));
    p.transitionTo(S::Ready, 0);
    p.transitionTo(S::Running, 1, CoreId{0});
    p.runFor(4);
    p.transitionTo(S::Ready, 5);  // preempted
    p.transitionTo(S::Running, 9, CoreId{0});
    EXPECT_EQ(p.preemptionCount(), 1u);
    EXPECT_EQ(p.firstRunTime(), 1);
    EXPECT_EQ(p.migrationCount(), 0u);  // same core
    EXPECT_EQ(p.remainingCpuTime(), 6);
}

TEST(Pcb, RejectsIllegalTransitions) {
    ProcessControlBlock p(1, spec("P", 0, BurstSequence::cpuOnly(3)));
    EXPECT_THROW(p.transitionTo(S::Running, 0, CoreId{0}), InvalidStateTransition);  // NEW->RUNNING
    EXPECT_THROW(p.transitionTo(S::Waiting, 0), InvalidStateTransition);
    p.transitionTo(S::Ready, 0);
    EXPECT_THROW(p.transitionTo(S::Waiting, 0), InvalidStateTransition);  // READY->WAITING
    EXPECT_THROW(p.transitionTo(S::Ready, 0), InvalidStateTransition);    // READY->READY
    EXPECT_EQ(p.state(), S::Ready);  // failed calls change nothing
}

TEST(Pcb, DispatchRequiresCoreAndOnlyDispatchTakesOne) {
    ProcessControlBlock p(1, spec("P", 0, BurstSequence::cpuOnly(3)));
    EXPECT_THROW(p.transitionTo(S::Ready, 0, CoreId{0}), InvalidOperation);
    p.transitionTo(S::Ready, 0);
    EXPECT_THROW(p.transitionTo(S::Running, 0), InvalidOperation);
    EXPECT_THROW(p.transitionTo(S::Running, 0, CoreId{-1}), InvalidOperation);
}

TEST(Pcb, ForcedTerminationMustUseKill) {
    ProcessControlBlock p(1, spec("P", 0, BurstSequence::cpuOnly(3)));
    p.transitionTo(S::Ready, 0);
    EXPECT_THROW(p.transitionTo(S::Terminated, 1), InvalidOperation);
    p.transitionTo(S::Running, 1, CoreId{0});
    p.runFor(1);
    EXPECT_THROW(p.transitionTo(S::Terminated, 2), InvalidOperation);  // bursts remain
    p.kill(2);
    EXPECT_EQ(p.state(), S::Terminated);
    EXPECT_TRUE(p.wasKilled());
    EXPECT_EQ(p.turnaroundTime(), 2);
    EXPECT_FALSE(p.waitingTime().has_value());  // undefined for killed processes
    EXPECT_FALSE(p.assignedCore().has_value());
    EXPECT_THROW(p.kill(3), InvalidStateTransition);
    EXPECT_THROW(p.transitionTo(S::Ready, 3), InvalidStateTransition);
}

TEST(Pcb, TimeCannotRunBackwards) {
    ProcessControlBlock p(1, spec("P", 5, BurstSequence::cpuOnly(3)));
    EXPECT_THROW(p.transitionTo(S::Ready, 4), TimeOrderViolation);  // before arrival
    p.transitionTo(S::Ready, 5);
    p.transitionTo(S::Running, 8, CoreId{0});
    EXPECT_THROW(p.kill(7), TimeOrderViolation);
}

TEST(Pcb, RunForGuards) {
    ProcessControlBlock p(1, spec("P", 0, BurstSequence::alternating({3, 2, 1})));
    EXPECT_THROW(p.runFor(1), InvalidOperation);  // not running
    p.transitionTo(S::Ready, 0);
    p.transitionTo(S::Running, 0, CoreId{0});
    EXPECT_THROW(p.runFor(0), InvalidOperation);
    EXPECT_THROW(p.runFor(4), InvalidOperation);  // past burst boundary
    EXPECT_TRUE(p.runFor(3));
    EXPECT_THROW(p.runFor(1), InvalidOperation);  // now on an I/O burst
    // Cannot be re-queued as READY with an I/O burst pending.
    EXPECT_THROW(p.transitionTo(S::Ready, 3), InvalidOperation);
}

TEST(Pcb, IoCompletionGuards) {
    ProcessControlBlock p(1, spec("P", 0, BurstSequence::alternating({3, 4, 1})));
    p.transitionTo(S::Ready, 0);
    p.transitionTo(S::Running, 0, CoreId{0});
    p.runFor(3);
    p.transitionTo(S::Waiting, 3);
    EXPECT_THROW(p.transitionTo(S::Ready, 7), InvalidOperation);  // I/O not completed
    EXPECT_THROW(p.completeIoBurst(6), InvalidOperation);         // only 3 of 4 ticks elapsed
    p.completeIoBurst(7);
    EXPECT_THROW(p.completeIoBurst(8), InvalidOperation);  // nothing pending
    p.transitionTo(S::Ready, 7);
}

TEST(Pcb, ResourceBookkeeping) {
    ProcessControlBlock p(1, spec("P", 0, BurstSequence::cpuOnly(3)));
    p.recordAllocation(7, 2);
    p.recordAllocation(7, 1);
    p.recordAllocation(9, 1);
    EXPECT_EQ(p.heldCount(7), 3);
    EXPECT_EQ(p.heldCount(8), 0);
    EXPECT_THROW(p.recordRelease(7, 4), InvalidOperation);
    EXPECT_THROW(p.recordRelease(8, 1), InvalidOperation);
    EXPECT_THROW(p.recordAllocation(7, 0), InvalidOperation);
    p.recordRelease(7, 3);
    EXPECT_EQ(p.heldResources().size(), 1u);  // fully released entries removed
    EXPECT_EQ(p.heldCount(9), 1);
}

TEST(Pcb, EffectivePriorityIsSeparateFromBase) {
    ProcessControlBlock p(1, spec("P", 0, BurstSequence::cpuOnly(3), 5));
    p.setEffectivePriority(1);
    EXPECT_EQ(p.effectivePriority(), 1);
    EXPECT_EQ(p.basePriority(), 5);
    p.resetEffectivePriority();
    EXPECT_EQ(p.effectivePriority(), 5);
}

TEST(Pcb, ContextIsSavedAndRestoredByValue) {
    ProcessControlBlock p(1, spec("P", 0, BurstSequence::cpuOnly(3)));
    CpuContext ctx;
    ctx.programCounter = 0x400000;
    ctx.registers[3] = 42;
    p.saveContext(ctx);
    EXPECT_EQ(p.savedContext(), ctx);
    EXPECT_EQ(p.contextSwitchCount(), 0u);
    p.recordContextSwitch();
    EXPECT_EQ(p.contextSwitchCount(), 1u);
}
