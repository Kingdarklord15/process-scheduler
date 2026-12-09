#include "workload/workload_generator.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <random>

#include "common/errors.hpp"

namespace sched {

namespace {

class Sampler {
public:
    explicit Sampler(std::uint64_t seed) : rng_(seed) {}

    /// Uniform in [0, 1) with 53 bits of precision.
    double unit() { return static_cast<double>(rng_() >> 11) * (1.0 / 9007199254740992.0); }

    double sample(const Distribution& d) {
        switch (d.kind) {
            case Distribution::Kind::Constant: return d.a;
            case Distribution::Kind::Uniform: return d.a + std::floor(unit() * (d.b - d.a + 1));  // integer-valued
            case Distribution::Kind::Exponential: return -d.a * std::log(1.0 - unit());
            case Distribution::Kind::Normal: {
                // Box-Muller
                const double u1 = 1.0 - unit(), u2 = unit();
                return d.a + d.b * std::sqrt(-2.0 * std::log(u1)) * std::cos(2.0 * std::numbers::pi * u2);
            }
        }
        return d.a;
    }

    SimTime ticks(const Distribution& d, SimTime minimum) {
        return std::max(minimum, static_cast<SimTime>(std::llround(sample(d))));
    }

    std::size_t index(std::size_t n) { return static_cast<std::size_t>(unit() * static_cast<double>(n)); }

private:
    std::mt19937_64 rng_;
};

ProcessSpec make(std::string name, SimTime arrival, Priority prio, std::vector<SimTime> bursts,
                 std::string category = "default") {
    return ProcessSpec{std::move(name), arrival, prio, BurstSequence::alternating(bursts), 0, std::nullopt,
                       std::move(category)};
}

}  // namespace

std::vector<ProcessSpec> generateWorkload(const WorkloadConfig& c) {
    if (c.categories.empty()) throw InvalidOperation("workload needs at least one category");
    if (c.resourceProbability > 0 && c.resourceTypes < 1) {
        throw InvalidOperation("resource usage requested but no resource types");
    }
    Sampler s(c.seed);
    std::vector<ProcessSpec> out;
    out.reserve(c.processes);
    SimTime arrival = 0;
    for (std::size_t i = 0; i < c.processes; ++i) {
        if (i > 0) arrival += s.ticks(c.interArrival, 0);
        const auto nCpu = static_cast<std::size_t>(s.ticks(c.cpuBursts, 1));
        std::vector<SimTime> bursts;
        for (std::size_t k = 0; k < nCpu; ++k) {
            if (k > 0) bursts.push_back(s.ticks(c.ioBurst, 1));
            bursts.push_back(s.ticks(c.cpuBurst, 1));
        }
        const auto prio = static_cast<Priority>(s.ticks(c.priority, 0));
        ProcessSpec p = make("P" + std::to_string(i + 1), arrival, prio, bursts,
                             c.categories[s.index(c.categories.size())]);
        p.memoryKb = s.ticks(c.memoryKb, 0);
        if (c.resourceProbability > 0 && s.unit() < c.resourceProbability && bursts[0] >= 2) {
            const auto r = static_cast<ResourceId>(s.index(static_cast<std::size_t>(c.resourceTypes)));
            const SimTime at = static_cast<SimTime>(s.index(static_cast<std::size_t>(bursts[0] - 1)));
            const SimTime len = 1 + static_cast<SimTime>(s.index(static_cast<std::size_t>(bursts[0] - at)));
            p.resources = {{ResourceAction::Kind::Acquire, at, r, 1}, {ResourceAction::Kind::Release, at + len, r, 1}};
        }
        out.push_back(std::move(p));
    }
    return out;
}

std::vector<std::string> presetNames() {
    return {"textbook", "cpu-bound", "io-bound", "mixed", "convoy", "multilevel"};
}

std::vector<ProcessSpec> presetWorkload(const std::string& name, std::size_t n, std::uint64_t seed) {
    if (name == "textbook") {
        return {make("P1", 0, 3, {5, 4, 3}), make("P2", 0, 1, {7, 2, 4}), make("P3", 2, 4, {2}),
                make("P4", 3, 2, {6, 3, 2}), make("P5", 6, 5, {1, 1, 1})};
    }
    WorkloadConfig c;
    c.processes = n;
    c.seed = seed;
    if (name == "cpu-bound") {
        c.cpuBursts = Distribution::constant(1);
        c.cpuBurst = Distribution::normal(40, 15);
        c.interArrival = Distribution::exponential(45);  // offered load ~0.9
        return generateWorkload(c);
    }
    if (name == "io-bound") {
        c.cpuBursts = Distribution::uniform(3, 8);
        c.cpuBurst = Distribution::exponential(2);
        c.ioBurst = Distribution::uniform(10, 30);
        c.interArrival = Distribution::exponential(13);  // offered load ~0.85
        return generateWorkload(c);
    }
    if (name == "mixed" || name == "multilevel") {
        // Two populations, interleaved by a second generator.
        WorkloadConfig inter = c;
        inter.cpuBursts = Distribution::uniform(2, 6);
        inter.cpuBurst = Distribution::exponential(3);
        inter.ioBurst = Distribution::uniform(4, 15);
        WorkloadConfig batch = c;
        batch.seed = seed ^ 0x9E3779B97F4A7C15ULL;
        batch.cpuBursts = Distribution::uniform(1, 2);
        batch.cpuBurst = Distribution::normal(30, 10);
        batch.ioBurst = Distribution::uniform(2, 6);
        const auto a = generateWorkload(inter);
        const auto b = generateWorkload(batch);
        Sampler pick(seed + 1);
        std::vector<ProcessSpec> out;
        out.reserve(n);
        SimTime arrival = 0;
        for (std::size_t i = 0; i < n; ++i) {
            // ~22 CPU ticks per process on average -> offered load ~0.85 on one core
            if (i > 0) arrival += pick.ticks(Distribution::exponential(26), 0);
            const bool isBatch = pick.unit() < 0.3;
            ProcessSpec p = isBatch ? b[i] : a[i];
            p.name = "P" + std::to_string(i + 1);
            p.arrivalTime = arrival;
            if (name == "multilevel") {
                p.category = isBatch ? "batch" : (pick.unit() < 0.2 ? "system" : "interactive");
            } else {
                p.category = isBatch ? "batch" : "interactive";
            }
            out.push_back(std::move(p));
        }
        return out;
    }
    if (name == "convoy") {
        std::vector<ProcessSpec> out{make("Big", 0, 5, {200})};
        Sampler s(seed);
        for (std::size_t i = 1; i < n; ++i) {
            out.push_back(make("P" + std::to_string(i + 1), static_cast<SimTime>(i), static_cast<Priority>(s.index(10)),
                               {s.ticks(Distribution::uniform(1, 4), 1)}));
        }
        return out;
    }
    throw InvalidOperation("unknown workload preset '" + name + "'");
}

}  // namespace sched
