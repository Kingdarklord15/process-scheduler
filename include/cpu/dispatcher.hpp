#pragma once

#include "common/types.hpp"
#include "cpu/cpu_core.hpp"
#include "process/pcb.hpp"

namespace sched {

/// Models the OS dispatcher's context-switch behaviour (not real hardware).
///
/// Cost rule: loading a process onto a core costs `switchCost` ticks unless
/// that process's context is still the one on the core (it was the last
/// process there). A core that has never run anything pays the cost only if
/// `chargeInitialDispatch` is set. During the switch the core is neither busy
/// nor idle: its time is counted as switching overhead.
///
/// Register model: when a process leaves a core its simulated registers are
/// saved into its PCB as a deterministic function of its progress; when it
/// is loaded again they are checked, which catches any bookkeeping bug that
/// would resume a process at the wrong point.
class Dispatcher {
public:
    Dispatcher(SimTime switchCost, bool chargeInitialDispatch)
        : switchCost_(switchCost), chargeInitial_(chargeInitialDispatch) {}

    [[nodiscard]] SimTime switchCost() const noexcept { return switchCost_; }

    /// Whether loading `pid` onto `core` is a context switch: a different
    /// process's context must be loaded (a never-used core counts only if
    /// `chargeInitialDispatch`). Counted even when the cost is 0 ticks.
    [[nodiscard]] bool isSwitch(const CpuCore& core, Pid pid) const noexcept;

    /// Ticks needed to put `pid` on `core`.
    [[nodiscard]] SimTime costFor(const CpuCore& core, Pid pid) const noexcept {
        return isSwitch(core, pid) ? switchCost_ : 0;
    }

    /// Registers a process would have after `pcb`'s current progress.
    [[nodiscard]] static CpuContext contextFor(const ProcessControlBlock& pcb) noexcept;

    /// Save the outgoing process's registers into its PCB.
    static void save(ProcessControlBlock& pcb) noexcept { pcb.saveContext(contextFor(pcb)); }

    /// Verify the registers being restored match the process's progress.
    /// Throws InvalidOperation on mismatch.
    static void restore(const ProcessControlBlock& pcb);

private:
    SimTime switchCost_;
    bool chargeInitial_;
};

}  // namespace sched
