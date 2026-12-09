#include "process/process_spec.hpp"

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
    if (spec.parent && *spec.parent <= 0) {
        throw InvalidProcessSpec("process '" + spec.name + "': parent PID must be positive");
    }
}

}  // namespace sched
