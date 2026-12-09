#include <gtest/gtest.h>

#include <limits>

#include "common/errors.hpp"
#include "process/burst.hpp"

using sched::Burst;
using sched::BurstSequence;
using sched::BurstType;
using sched::InvalidProcessSpec;

TEST(BurstSequence, AlternatingBuildsCpuIoCpu) {
    const auto seq = BurstSequence::alternating({5, 4, 3});
    ASSERT_EQ(seq.size(), 3u);
    EXPECT_EQ(seq[0], (Burst{BurstType::Cpu, 5}));
    EXPECT_EQ(seq[1], (Burst{BurstType::Io, 4}));
    EXPECT_EQ(seq[2], (Burst{BurstType::Cpu, 3}));
    EXPECT_EQ(seq.totalCpu(), 8);
    EXPECT_EQ(seq.totalIo(), 4);
    EXPECT_EQ(seq.cpuBurstCount(), 2u);
    EXPECT_EQ(seq.toString(), "CPU5 IO4 CPU3");
}

TEST(BurstSequence, CpuOnly) {
    const auto seq = BurstSequence::cpuOnly(10);
    EXPECT_EQ(seq.size(), 1u);
    EXPECT_EQ(seq.totalCpu(), 10);
    EXPECT_EQ(seq.totalIo(), 0);
}

TEST(BurstSequence, RejectsEmpty) {
    EXPECT_THROW(BurstSequence(std::vector<Burst>{}), InvalidProcessSpec);
}

TEST(BurstSequence, RejectsZeroCpuBurst) {  // edge case: zero CPU burst
    EXPECT_THROW(BurstSequence::cpuOnly(0), InvalidProcessSpec);
    EXPECT_THROW(BurstSequence::alternating({5, 2, 0}), InvalidProcessSpec);
}

TEST(BurstSequence, RejectsZeroOrNegativeIoBurst) {
    EXPECT_THROW(BurstSequence::alternating({5, 0, 3}), InvalidProcessSpec);
    EXPECT_THROW(BurstSequence::alternating({5, -1, 3}), InvalidProcessSpec);
}

TEST(BurstSequence, MustStartAndEndWithCpu) {
    EXPECT_THROW(BurstSequence({{BurstType::Io, 3}, {BurstType::Cpu, 3}}), InvalidProcessSpec);
    EXPECT_THROW(BurstSequence::alternating({5, 4}), InvalidProcessSpec);  // ends with IO
}

TEST(BurstSequence, MustAlternate) {
    EXPECT_THROW(BurstSequence({{BurstType::Cpu, 3}, {BurstType::Cpu, 3}}), InvalidProcessSpec);
    EXPECT_THROW(
        BurstSequence({{BurstType::Cpu, 1}, {BurstType::Io, 1}, {BurstType::Io, 1}, {BurstType::Cpu, 1}}),
        InvalidProcessSpec);
}

TEST(BurstSequence, RejectsOverflowingTotals) {
    const auto big = std::numeric_limits<sched::SimTime>::max();
    EXPECT_THROW(BurstSequence::alternating({big, 1, 1}), InvalidProcessSpec);
}
