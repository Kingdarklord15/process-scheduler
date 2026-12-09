#include "common/errors.hpp"

namespace sched {

ProcessNotFound::ProcessNotFound(Pid pid)
    : SchedulerError("process " + std::to_string(pid) + " not found"), pid_(pid) {}

}  // namespace sched
