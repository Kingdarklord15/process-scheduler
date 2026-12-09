// Phase 1 demonstration: drives two processes from the spec (P1, P2) through
// their states by hand on one core and prints the process table after each
// step. There is no scheduler yet; the order of events below is written out
// manually to show the PCB and ProcessManager working. Scheduling policies
// and the event engine arrive in Phases 2-3.

#include <iomanip>
#include <iostream>
#include <string>

#include "common/errors.hpp"
#include "process/process_manager.hpp"

using namespace sched;
using S = ProcessState;

namespace {

std::string opt(const std::optional<SimTime>& v) { return v ? std::to_string(*v) : "-"; }

void printTable(const ProcessManager& pm, SimTime now, const std::string& event) {
    std::cout << "\n[t=" << now << "] " << event << '\n';
    std::cout << std::left << std::setw(5) << "PID" << std::setw(6) << "Name" << std::setw(12)
              << "State" << std::setw(6) << "Core" << std::setw(18) << "Bursts"
              << std::setw(10) << "Burst#" << std::setw(8) << "RemCPU" << std::setw(7) << "Ready"
              << std::setw(6) << "Resp" << std::setw(5) << "TAT" << '\n';
    for (const auto& p : pm.snapshotAll()) {
        std::cout << std::left << std::setw(5) << p.pid() << std::setw(6) << p.name()
                  << std::setw(12) << toString(p.state()) << std::setw(6)
                  << (p.assignedCore() ? std::to_string(*p.assignedCore()) : "-") << std::setw(18)
                  << p.bursts().toString() << std::setw(10)
                  << (p.allBurstsComplete() ? std::string("done")
                                            : std::to_string(p.currentBurstIndex()))
                  << std::setw(8) << p.remainingCpuTime() << std::setw(7) << p.readyQueueTime()
                  << std::setw(6) << opt(p.responseTime()) << std::setw(5)
                  << opt(p.turnaroundTime()) << '\n';
    }
}

}  // namespace

int main() {
    try {
        ProcessManager pm;
        const Pid p1 = pm.create({"P1", 0, 1, BurstSequence::alternating({5, 4, 3}), 64, std::nullopt, "default"});
        const Pid p2 = pm.create({"P2", 1, 2, BurstSequence::alternating({7, 2, 4}), 128, p1, "default"});
        printTable(pm, 0, "P1 created, P2 created as child of P1 (both NEW)");

        pm.admit(p1, 0);
        pm.transition(p1, S::Running, 0, CoreId{0});
        printTable(pm, 0, "P1 admitted and dispatched on core 0");

        pm.admit(p2, 1);
        printTable(pm, 1, "P2 arrives and is admitted (READY)");

        pm.modify(p1, [](ProcessControlBlock& p) { p.runFor(5); });
        pm.transition(p1, S::Waiting, 5);
        pm.transition(p2, S::Running, 5, CoreId{0});
        printTable(pm, 5, "P1 finishes CPU burst, blocks for I/O; P2 dispatched");

        pm.modify(p1, [](ProcessControlBlock& p) { p.completeIoBurst(9); });
        pm.transition(p1, S::Ready, 9);
        printTable(pm, 9, "P1 I/O completes (READY)");

        pm.modify(p2, [](ProcessControlBlock& p) { p.runFor(7); });
        pm.transition(p2, S::Waiting, 12);
        pm.transition(p1, S::Running, 12, CoreId{0});
        printTable(pm, 12, "P2 blocks for I/O; P1 dispatched");

        pm.modify(p2, [](ProcessControlBlock& p) { p.completeIoBurst(14); });
        pm.transition(p2, S::Ready, 14);
        pm.modify(p1, [](ProcessControlBlock& p) { p.runFor(3); });
        pm.transition(p1, S::Terminated, 15);
        pm.transition(p2, S::Running, 15, CoreId{0});
        printTable(pm, 15, "P1 exits; P2 dispatched");

        pm.modify(p2, [](ProcessControlBlock& p) { p.runFor(4); });
        pm.transition(p2, S::Terminated, 19);
        printTable(pm, 19, "P2 exits");

        std::cout << "\nRejected transition demo: ";
        try {
            pm.transition(p2, S::Ready, 20);
        } catch (const InvalidStateTransition& e) {
            std::cout << e.what() << '\n';
        }
        for (const auto& p : pm.snapshotAll()) {
            std::cout << p.name() << ": turnaround=" << opt(p.turnaroundTime())
                      << " waiting(TAT-CPU-IO)=" << opt(p.waitingTime())
                      << " ready-queue time=" << p.readyQueueTime() << '\n';
        }
        return 0;
    } catch (const SchedulerError& e) {
        std::cerr << "error: " << e.what() << '\n';
        return 1;
    }
}
