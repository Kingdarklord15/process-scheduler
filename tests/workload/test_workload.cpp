// Phase 10: workload generator and policy factory.

#include <gtest/gtest.h>

#include <set>

#include "common/errors.hpp"
#include "scheduler/round_robin.hpp"
#include "scheduler/policy_factory.hpp"
#include "test_util.hpp"
#include "workload/workload_generator.hpp"

using namespace sched;

TEST(Workload, SameSeedSameWorkload) {
    WorkloadConfig c;
    c.processes = 200;
    c.seed = 7;
    const auto a = generateWorkload(c);
    const auto b = generateWorkload(c);
    ASSERT_EQ(a.size(), 200u);
    for (std::size_t i = 0; i < a.size(); ++i) {
        EXPECT_EQ(a[i].arrivalTime, b[i].arrivalTime);
        EXPECT_EQ(a[i].bursts, b[i].bursts);
        EXPECT_EQ(a[i].priority, b[i].priority);
    }
    c.seed = 8;
    const auto d = generateWorkload(c);
    bool differs = false;
    for (std::size_t i = 0; i < a.size(); ++i) differs |= !(a[i].bursts == d[i].bursts);
    EXPECT_TRUE(differs);
}

TEST(Workload, PinnedOutputForSeedIsStableAcrossPlatforms) {
    // The generator avoids <random> distributions, so this exact output must
    // hold on any standard library. If this fails, published benchmarks are
    // no longer reproducible.
    WorkloadConfig c;
    c.processes = 3;
    c.seed = 1;
    const auto w = generateWorkload(c);
    std::string got;
    for (const auto& p : w) got += std::to_string(p.arrivalTime) + ":" + p.bursts.toString() + ";";
    EXPECT_EQ(got, "0:CPU1;2:CPU5 IO2 CPU7 IO8 CPU1 IO8 CPU12;3:CPU13 IO7 CPU3;");
}

TEST(Workload, RespectsShapeAndBounds) {
    WorkloadConfig c;
    c.processes = 500;
    c.cpuBursts = Distribution::uniform(2, 3);
    c.priority = Distribution::uniform(0, 4);
    c.categories = {"a", "b"};
    const auto w = generateWorkload(c);
    SimTime last = 0;
    std::set<std::string> cats;
    for (const auto& p : w) {
        EXPECT_GE(p.arrivalTime, last);
        last = p.arrivalTime;
        EXPECT_GE(p.bursts.cpuBurstCount(), 2u);
        EXPECT_LE(p.bursts.cpuBurstCount(), 3u);
        EXPECT_GE(p.priority, 0);
        EXPECT_LE(p.priority, 4);
        cats.insert(p.category);
    }
    EXPECT_EQ(cats, (std::set<std::string>{"a", "b"}));
}

TEST(Workload, ResourceScriptsAreValid) {
    WorkloadConfig c;
    c.processes = 300;
    c.resourceProbability = 0.5;
    c.resourceTypes = 2;
    const auto w = generateWorkload(c);
    int withScript = 0;
    for (const auto& p : w) {
        EXPECT_NO_THROW(validate(p));
        withScript += !p.resources.empty();
    }
    EXPECT_GT(withScript, 50);
    EngineConfig e;
    e.resourceTypes = {{"A", 1}, {"B", 1}};
    const auto r = simulate(w, std::make_unique<RoundRobinScheduler>(4), e);
    EXPECT_EQ(r.summary.completed, w.size());  // single lock per process: no deadlock possible
}

TEST(Workload, PresetsRunUnderEveryStandardPolicy) {
    for (const auto& preset : presetNames()) {
        const auto w = presetWorkload(preset, 60, 3);
        ASSERT_FALSE(w.empty()) << preset;
        for (const auto& spec : standardPolicySpecs()) {
            const auto r = simulate(w, makePolicy(spec));
            EXPECT_EQ(r.summary.completed, w.size()) << preset << " " << spec;
        }
    }
    EXPECT_THROW((void)presetWorkload("nope", 10, 1), InvalidOperation);
}

TEST(PolicyFactory, ParsesSpecs) {
    EXPECT_EQ(makePolicy("fcfs")->name(), "FCFS");
    EXPECT_EQ(makePolicy("sjf")->name(), "SJF");
    EXPECT_EQ(makePolicy("srtf")->name(), "SRTF");
    EXPECT_EQ(makePolicy("rr")->name(), "RR(q=4)");
    EXPECT_EQ(makePolicy("rr:12")->name(), "RR(q=12)");
    EXPECT_EQ(makePolicy("priority")->name(), "Priority(non-preemptive)");
    EXPECT_EQ(makePolicy("priority-p:aging=5")->name(), "Priority(preemptive, aging=5)");
    EXPECT_EQ(makePolicy("mlfq:2/4:boost=50:aging=9")->name(), "MLFQ(q=2/4/FCFS, boost=50, aging=9)");
    EXPECT_EQ(makePolicy("percore:4:rr:8:steal:balance=10")->name(), "PerCore[RR(q=8), steal, balance=10]");
    EXPECT_TRUE(makePolicy("mlq")->isPreemptive());
    EXPECT_THROW((void)makePolicy("lottery"), InvalidOperation);
    EXPECT_THROW((void)makePolicy("rr:x"), InvalidOperation);
    EXPECT_THROW((void)makePolicy("rr:0"), InvalidOperation);
}
