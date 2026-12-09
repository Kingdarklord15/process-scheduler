#include "process/process_spec.hpp"

#include <algorithm>
#include <map>

#include "common/errors.hpp"

namespace sched {

void validate(const ProcessSpec& spec) {
    if (spec.name.empty()) {
        throw InvalidProcessSpec("process name must not be empty");
    }
    if (spec.arrivalTime < 0) {
        throw InvalidProcessSpec("process '" + spec.name + "': arrival time must be >= 0, got " +
                                 std::to_string(spec.arrivalTime));
    }
    if (spec.memoryKb < 0) {
        throw InvalidProcessSpec("process '" + spec.name + "': memory requirement must be >= 0");
    }
    if (spec.category.empty()) {
        throw InvalidProcessSpec("process '" + spec.name + "': category must not be empty");
    }
    if (spec.affinityMask == 0) {
        throw InvalidProcessSpec("process '" + spec.name + "': affinity mask allows no core");
    }
    SimTime last = 0;
    std::map<ResourceId, std::int32_t> held;
    for (const auto& a : spec.resources) {
        const std::string where = "process '" + spec.name + "' resource step at cpu " + std::to_string(a.atCpu);
        if (a.atCpu < last) throw InvalidProcessSpec(where + ": steps must be ordered by atCpu");
        last = a.atCpu;
        if (a.resource < 0) throw InvalidProcessSpec(where + ": negative resource id");
        if (a.count <= 0) throw InvalidProcessSpec(where + ": count must be > 0");
        if (a.kind == ResourceAction::Kind::Acquire) {
            if (a.atCpu < 0 || a.atCpu >= spec.bursts.totalCpu()) {
                throw InvalidProcessSpec(where + ": acquire must be before the last CPU tick");
            }
            held[a.resource] += a.count;
        } else {
            if (a.atCpu < 0 || a.atCpu > spec.bursts.totalCpu()) {
                throw InvalidProcessSpec(where + ": release beyond the process's CPU time");
            }
            if (held[a.resource] < a.count) throw InvalidProcessSpec(where + ": releases more than it holds");
            held[a.resource] -= a.count;
        }
    }
    if (spec.parent && *spec.parent <= 0) {
        throw InvalidProcessSpec("process '" + spec.name + "': parent PID must be positive");
    }
}

ResourceVector maxClaim(const std::vector<ResourceAction>& script, std::size_t types) {
    ResourceVector cur(types, 0), peak(types, 0);
    for (const auto& a : script) {
        const auto i = static_cast<std::size_t>(a.resource);
        if (i >= types) throw InvalidProcessSpec("resource id " + std::to_string(a.resource) + " does not exist");
        cur[i] += a.kind == ResourceAction::Kind::Acquire ? a.count : -a.count;
        peak[i] = std::max(peak[i], cur[i]);
    }
    return peak;
}

}  // namespace sched
