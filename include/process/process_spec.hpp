#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "common/types.hpp"
#include "process/burst.hpp"
#include "resources/resource_types.hpp"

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
    /// Resource script: acquire/release steps at given points of CPU progress,
    /// ordered by `atCpu`. Acquires must happen strictly before the last CPU
    /// tick; anything still held at exit is released automatically.
    std::vector<ResourceAction> resources{};
};

/// Largest number of instances of each resource the script holds at once
/// (its maximum claim for Banker's algorithm).
[[nodiscard]] ResourceVector maxClaim(const std::vector<ResourceAction>& script, std::size_t types);

/// Throws `InvalidProcessSpec` if the spec is malformed. (Burst-shape rules are
/// already enforced by `BurstSequence` itself.)
void validate(const ProcessSpec& spec);

}  // namespace sched
