#include "process/process_manager.hpp"

#include <mutex>
#include <set>
#include <string>
#include <utility>

#include "common/errors.hpp"

namespace sched {

ProcessManager::ProcessManager(Config config) : config_(config) {
    if (config_.maxActiveProcesses == 0) {
        throw InvalidOperation("maxActiveProcesses must be at least 1");
    }
}

ProcessControlBlock& ProcessManager::at(Pid pid) {
    if (pid < 1 || static_cast<std::size_t>(pid) > table_.size()) throw ProcessNotFound(pid);
    return table_[static_cast<std::size_t>(pid - 1)];
}

const ProcessControlBlock& ProcessManager::at(Pid pid) const {
    if (pid < 1 || static_cast<std::size_t>(pid) > table_.size()) throw ProcessNotFound(pid);
    return table_[static_cast<std::size_t>(pid - 1)];
}

void ProcessManager::onStateChange(ProcessState from, ProcessState to) noexcept {
    if (from == to) return;
    if (!isActive(from) && isActive(to)) ++active_;
    if (isActive(from) && !isActive(to)) --active_;
    if (to == ProcessState::Terminated) terminated_.fetch_add(1, std::memory_order_relaxed);
}

Pid ProcessManager::create(ProcessSpec spec) {
    validate(spec);  // cheap checks before taking the lock

    auto lock = writeLock();
    if (spec.parent) {
        if (at(*spec.parent).state() == ProcessState::Terminated) {
            throw InvalidOperation("parent PID " + std::to_string(*spec.parent) +
                                   " is TERMINATED and cannot create children");
        }
    }

    const Pid pid = nextPid_;
    const std::optional<Pid> parent = spec.parent;
    // Construct first: if the PCB constructor throws, no PID is consumed and
    // the table is untouched (strong exception guarantee).
    ProcessControlBlock pcb(pid, std::move(spec));
    if (parent) {
        at(*parent).addChild(pid);  // std::set insert; may throw only bad_alloc
    }
    try {
        table_.push_back(std::move(pcb));
    } catch (...) {
        if (parent) at(*parent).removeChild(pid);
        throw;
    }
    ++nextPid_;
    created_.fetch_add(1, std::memory_order_relaxed);
    return pid;
}

bool ProcessManager::admit(Pid pid, SimTime now) {
    auto lock = writeLock();
    ProcessControlBlock& pcb = at(pid);
    if (pcb.state() != ProcessState::New) {
        throw InvalidStateTransition("PID " + std::to_string(pid) + " cannot be admitted from " +
                                     std::string(toString(pcb.state())));
    }
    if (now < pcb.arrivalTime()) {
        throw TimeOrderViolation("PID " + std::to_string(pid) + " admitted at t=" +
                                 std::to_string(now) + " before its arrival at t=" +
                                 std::to_string(pcb.arrivalTime()));
    }
    if (active_ >= config_.maxActiveProcesses) {
        return false;
    }
    pcb.transitionTo(ProcessState::Ready, now);
    onStateChange(ProcessState::New, ProcessState::Ready);
    return true;
}

void ProcessManager::transition(Pid pid, ProcessState to, SimTime now, std::optional<CoreId> core) {
    auto lock = writeLock();
    ProcessControlBlock& pcb = at(pid);
    const ProcessState from = pcb.state();
    if (from == ProcessState::New && to == ProcessState::Ready) {
        throw InvalidOperation("use admit() for NEW -> READY so admission control applies");
    }
    pcb.transitionTo(to, now, core);
    onStateChange(from, to);
}

void ProcessManager::collectSubtree(Pid pid, std::vector<Pid>& postOrder) const {
    // Iterative post-order DFS: process trees can be deep, so avoid recursion.
    struct Frame {
        Pid pid;
        bool expanded;
    };
    std::vector<Frame> stack{{pid, false}};
    while (!stack.empty()) {
        Frame f = stack.back();
        stack.pop_back();
        if (f.expanded) {
            postOrder.push_back(f.pid);
            continue;
        }
        stack.push_back({f.pid, true});
        const auto& kids = at(f.pid).children();
        // Push in reverse so lower child PIDs are visited (and killed) first.
        for (auto it = kids.rbegin(); it != kids.rend(); ++it) {
            stack.push_back({*it, false});
        }
    }
}

std::vector<Pid> ProcessManager::terminate(Pid pid, SimTime now, ChildPolicy policy) {
    auto lock = writeLock();
    ProcessControlBlock& target = at(pid);
    if (target.state() == ProcessState::Terminated) {
        throw InvalidStateTransition("PID " + std::to_string(pid) + " is already TERMINATED");
    }

    std::vector<Pid> victims;
    if (policy == ChildPolicy::Cascade) {
        collectSubtree(pid, victims);
    } else {
        victims.push_back(pid);
    }

    // Validate every victim before mutating anything (all-or-nothing).
    for (Pid v : victims) {
        const ProcessControlBlock& p = at(v);
        if (p.state() != ProcessState::Terminated && now < p.stateEnteredAt()) {
            throw TimeOrderViolation("terminate at t=" + std::to_string(now) +
                                     " precedes last event of PID " + std::to_string(v));
        }
    }

    std::vector<Pid> killed;
    for (Pid v : victims) {
        ProcessControlBlock& p = at(v);
        if (p.state() == ProcessState::Terminated) continue;  // already-dead descendant
        const ProcessState from = p.state();
        p.kill(now);
        onStateChange(from, ProcessState::Terminated);
        killed.push_back(v);
    }

    if (policy == ChildPolicy::Orphan) {
        // Children survive without a parent (as if re-parented to init).
        const std::set<Pid> orphans = target.children();
        for (Pid child : orphans) {
            at(child).detachFromParent();
            target.removeChild(child);
        }
    }
    if (const auto parent = target.parentPid()) {
        if (*parent >= 1 && static_cast<std::size_t>(*parent) <= table_.size()) at(*parent).removeChild(pid);
    }
    return killed;
}

ProcessControlBlock ProcessManager::snapshot(Pid pid) const {
    auto lock = readLock();
    return at(pid);
}

std::vector<ProcessControlBlock> ProcessManager::snapshotAll() const {
    auto lock = readLock();
    std::vector<ProcessControlBlock> out;
    out.reserve(table_.size());
    for (const auto& pcb : table_) out.push_back(pcb);
    return out;
}

std::vector<Pid> ProcessManager::pidsInState(ProcessState s) const {
    auto lock = readLock();
    std::vector<Pid> out;
    for (const auto& pcb : table_) {
        if (pcb.state() == s) out.push_back(pcb.pid());
    }
    return out;
}

ProcessState ProcessManager::stateOf(Pid pid) const {
    auto lock = readLock();
    return at(pid).state();
}

bool ProcessManager::contains(Pid pid) const {
    auto lock = readLock();
    return pid >= 1 && static_cast<std::size_t>(pid) <= table_.size();
}

std::size_t ProcessManager::size() const {
    auto lock = readLock();
    return table_.size();
}

std::size_t ProcessManager::activeCount() const {
    auto lock = readLock();
    return active_;
}

}  // namespace sched
