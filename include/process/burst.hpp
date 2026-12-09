#pragma once

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <vector>

#include "common/types.hpp"

namespace sched {

enum class BurstType : std::uint8_t { Cpu, Io };

struct Burst {
    BurstType type;
    SimTime duration;

    friend bool operator==(const Burst&, const Burst&) = default;
};

/// An immutable, validated sequence of bursts with the shape CPU (IO CPU)*.
///
/// Invariants (checked on construction, `InvalidProcessSpec` otherwise):
///  - non-empty, starts and ends with a CPU burst,
///  - CPU and I/O strictly alternate,
///  - every duration is > 0.
class BurstSequence {
public:
    /// Build from an explicit list of bursts.
    explicit BurstSequence(std::vector<Burst> bursts);

    /// Convenience: alternating durations starting with CPU,
    /// e.g. {5, 4, 3} == CPU 5, IO 4, CPU 3.
    static BurstSequence alternating(std::initializer_list<SimTime> durations);
    static BurstSequence alternating(const std::vector<SimTime>& durations);

    /// A single CPU burst (purely CPU-bound process).
    static BurstSequence cpuOnly(SimTime duration);

    [[nodiscard]] const std::vector<Burst>& bursts() const noexcept { return bursts_; }
    [[nodiscard]] std::size_t size() const noexcept { return bursts_.size(); }
    [[nodiscard]] const Burst& operator[](std::size_t i) const { return bursts_.at(i); }

    [[nodiscard]] SimTime totalCpu() const noexcept { return totalCpu_; }
    [[nodiscard]] SimTime totalIo() const noexcept { return totalIo_; }
    [[nodiscard]] std::size_t cpuBurstCount() const noexcept { return (bursts_.size() + 1) / 2; }

    /// Human-readable form, e.g. "CPU5 IO4 CPU3".
    [[nodiscard]] std::string toString() const;

    friend bool operator==(const BurstSequence&, const BurstSequence&) = default;

private:
    std::vector<Burst> bursts_;
    SimTime totalCpu_ = 0;
    SimTime totalIo_ = 0;
};

}  // namespace sched
