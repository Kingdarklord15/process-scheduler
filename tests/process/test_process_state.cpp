#include <gtest/gtest.h>

#include <set>
#include <utility>

#include "process/process_state.hpp"

using sched::ProcessState;
using S = ProcessState;

TEST(ProcessState, NamesAreUpperCase) {
    EXPECT_EQ(sched::toString(S::New), "NEW");
    EXPECT_EQ(sched::toString(S::Ready), "READY");
    EXPECT_EQ(sched::toString(S::Running), "RUNNING");
    EXPECT_EQ(sched::toString(S::Waiting), "WAITING");
    EXPECT_EQ(sched::toString(S::Terminated), "TERMINATED");
}

// Exhaustive check of all 25 (from, to) pairs against the documented table.
TEST(ProcessState, TransitionTableIsExactlyAsDocumented) {
    const std::set<std::pair<S, S>> legal{
        {S::New, S::Ready},          {S::Ready, S::Running},       {S::Running, S::Ready},
        {S::Running, S::Waiting},    {S::Waiting, S::Ready},       {S::Running, S::Terminated},
        {S::New, S::Terminated},     {S::Ready, S::Terminated},    {S::Waiting, S::Terminated},
    };
    for (S from : sched::kAllProcessStates) {
        for (S to : sched::kAllProcessStates) {
            EXPECT_EQ(sched::isValidTransition(from, to), legal.contains({from, to}))
                << sched::toString(from) << " -> " << sched::toString(to);
        }
    }
}

TEST(ProcessState, ForcedTerminationClassification) {
    EXPECT_TRUE(sched::isForcedTermination(S::New, S::Terminated));
    EXPECT_TRUE(sched::isForcedTermination(S::Ready, S::Terminated));
    EXPECT_TRUE(sched::isForcedTermination(S::Waiting, S::Terminated));
    EXPECT_FALSE(sched::isForcedTermination(S::Running, S::Terminated));
    EXPECT_FALSE(sched::isForcedTermination(S::Ready, S::Running));
}

TEST(ProcessState, ActiveStates) {
    EXPECT_FALSE(sched::isActive(S::New));
    EXPECT_TRUE(sched::isActive(S::Ready));
    EXPECT_TRUE(sched::isActive(S::Running));
    EXPECT_TRUE(sched::isActive(S::Waiting));
    EXPECT_FALSE(sched::isActive(S::Terminated));
}
