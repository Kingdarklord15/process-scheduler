#include "cpu/dispatcher.hpp"

#include <string>

#include "common/errors.hpp"

namespace sched {

bool Dispatcher::isSwitch(const CpuCore& core, Pid pid) const noexcept {
    if (!core.lastPid) return chargeInitial_;
    return *core.lastPid != pid;
}

CpuContext Dispatcher::contextFor(const ProcessControlBlock& pcb) noexcept {
    CpuContext ctx;
    const auto pid = static_cast<std::uint64_t>(pcb.pid());
    const auto used = static_cast<std::uint64_t>(pcb.cpuTimeUsed());
    ctx.programCounter = 0x400000ULL + (pid << 20) + used * 4;  // one "instruction" per tick
    ctx.stackPointer = 0x7fff0000ULL - (pid << 16);
    ctx.registers[0] = used;
    ctx.registers[1] = static_cast<std::uint64_t>(pcb.remainingCpuTime());
    ctx.registers[2] = pid;
    return ctx;
}

void Dispatcher::restore(const ProcessControlBlock& pcb) {
    if (pcb.cpuTimeUsed() == 0) return;  // never ran: nothing saved yet
    if (pcb.savedContext() != contextFor(pcb)) {
        throw InvalidOperation("PID " + std::to_string(pcb.pid()) +
                               ": saved context does not match process progress");
    }
}

}  // namespace sched
