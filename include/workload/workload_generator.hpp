#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "process/process_spec.hpp"

namespace sched {

/// A random distribution for workload parameters. Sampling uses a
/// hand-written transform over a 64-bit Mersenne Twister rather than
/// <random>'s distributions, whose outputs differ between standard-library
/// implementations: the same seed produces the same workload everywhere.
struct Distribution {
    enum class Kind : std::uint8_t { Constant, Uniform, Exponential, Normal };
    Kind kind = Kind::Constant;
    double a = 0;  ///< constant value / uniform low / exponential mean / normal mean
    double b = 0;  ///< uniform high (inclusive) / normal standard deviation
    // Uniform draws integers in [a, b]; results are rounded to whole ticks.

    static Distribution constant(double v) { return {Kind::Constant, v, 0}; }
    static Distribution uniform(double lo, double hi) { return {Kind::Uniform, lo, hi}; }
    static Distribution exponential(double mean) { return {Kind::Exponential, mean, 0}; }
    static Distribution normal(double mean, double sd) { return {Kind::Normal, mean, sd}; }
};

struct WorkloadConfig {
    std::size_t processes = 100;
    std::uint64_t seed = 42;
    Distribution interArrival = Distribution::exponential(4);  ///< gap between arrivals
    Distribution cpuBurst = Distribution::exponential(8);      ///< each CPU burst (>= 1)
    Distribution ioBurst = Distribution::uniform(2, 12);       ///< each I/O burst (>= 1)
    Distribution cpuBursts = Distribution::uniform(1, 4);      ///< number of CPU bursts (>= 1)
    Distribution priority = Distribution::uniform(0, 9);
    Distribution memoryKb = Distribution::constant(0);
    std::vector<std::string> categories{"default"};          ///< chosen uniformly
    /// Resource usage: with this probability a process locks one random
    /// resource type for part of its first CPU burst (needs >= 1 type).
    double resourceProbability = 0;
    int resourceTypes = 0;
};

/// Generate a reproducible workload: PIDs/names P1..Pn in arrival order.
[[nodiscard]] std::vector<ProcessSpec> generateWorkload(const WorkloadConfig& config);

/// Predefined benchmark workloads:
///  "textbook"    - the 5-process example used in the docs (fixed, ignores n/seed)
///  "cpu-bound"   - long CPU bursts, no I/O
///  "io-bound"    - many short CPU bursts with long I/O
///  "mixed"       - 70% interactive (short bursts + I/O), 30% batch (long CPU)
///  "convoy"      - one huge job arriving first, then many short ones
///  "multilevel"  - system / interactive / batch categories for MLQ
[[nodiscard]] std::vector<ProcessSpec> presetWorkload(const std::string& name, std::size_t n, std::uint64_t seed);
[[nodiscard]] std::vector<std::string> presetNames();

}  // namespace sched
