#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "common/types.hpp"

namespace sched {

/// Instance counts, indexed by ResourceId.
using ResourceVector = std::vector<std::int32_t>;

/// One step of a process's resource script. `atCpu` is the process's CPU
/// progress (ticks executed so far) at which the step happens, i.e. before it
/// executes tick `atCpu + 1`.
struct ResourceAction {
    enum class Kind : std::uint8_t { Acquire, Release };
    Kind kind;
    SimTime atCpu;
    ResourceId resource;
    std::int32_t count = 1;

    friend bool operator==(const ResourceAction&, const ResourceAction&) = default;
};

/// Snapshot of the resource-allocation state, in the classic matrix form.
struct ResourceState {
    std::vector<std::string> names;
    ResourceVector total;
    ResourceVector available;
    std::map<Pid, ResourceVector> allocation;  ///< only processes holding something
    std::map<Pid, ResourceVector> request;     ///< only processes waiting
    std::map<Pid, ResourceVector> maximum;     ///< declared claims (Banker's)
};

[[nodiscard]] inline bool lessOrEqual(const ResourceVector& a, const ResourceVector& b) {
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (a[i] > b[i]) return false;
    }
    return true;
}

[[nodiscard]] inline bool isZero(const ResourceVector& a) {
    for (auto v : a) {
        if (v != 0) return false;
    }
    return true;
}

}  // namespace sched
