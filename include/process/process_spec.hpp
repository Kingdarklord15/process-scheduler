#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include "common/types.hpp"
#include "process/burst.hpp"

namespace sched {

/// Everything needed to create a process. Plain data; validated by
/// `validate()` and again by the PCB constructor.
struct ProcessSpec {
    std::string name;
    SimTime arrivalTime = 0;
    Priority priority = 0;
    BurstSequence bursts;
    MemoryKb memoryKb = 0;
    std::optional<Pid> parent;
    /// Process class used by multilevel-queue scheduling ("system",
    /// "interactive", "batch", ...). Other policies ignore it.
    std::string category = "default";
    /// CPU affinity: bit i set = may run on core i. Default: any core.
    std::uint64_t affinityMask = ~std::uint64_t{0};
};

/// Throws `InvalidProcessSpec` if the spec is malformed. (Burst-shape rules are
/// already enforced by `BurstSequence` itself.)
void validate(const ProcessSpec& spec);

}  // namespace sched
