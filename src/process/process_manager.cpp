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
    const auto it = table_.find(pid);
    if (it == table_.end()) throw ProcessNotFound(pid);
    return it->second;
}

const ProcessControlBlock& ProcessManager::at(Pid pid) const {
    const auto it = table_.find(pid);
    if (it == table_.end()) throw ProcessNotFound(pid);
    return it->second;
}

void ProcessManager::onStateChange(ProcessState from, ProcessState to) noexcept {
    if (from == to) return;
    if (!isActive(from) && isActive(to)) ++active_;
    if (isActive(from) && !isActive(to)) --active_;
    if (to == ProcessState::Terminated) terminated_.fetch_add(1, std::memory_order_relaxed);
}

Pid ProcessManager::create(ProcessSpec spec) {
    validate(spec);  // cheap checks before taking the lock

    std::unique_lock lock(mutex_);
    if (spec.parent) {
        const auto it = table_.find(*spec.parent);
        if (it == table_.end()) throw ProcessNotFound(*spec.parent);
        if (it->second.state() == ProcessState::Terminated) {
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
        table_.emplace(pid, std::move(pcb));
    } catch (...) {
        if (parent) at(*parent).removeChild(pid);
        throw;
    }
    ++nextPid_;
    created_.fetch_add(1, std::memory_order_relaxed);
    return pid;
}

bool ProcessManager::admit(Pid pid, SimTime now) {
    std::unique_lock lock(mutex_);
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
    std::unique_lock lock(mutex_);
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
    std::unique_lock lock(mutex_);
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
        if (const auto it = table_.find(*parent); it != table_.end()) {
            it->second.removeChild(pid);
        }
    }
    return killed;
}

void ProcessManager::modify(Pid pid, const std::function<void(ProcessControlBlock&)>& fn) {
    std::unique_lock lock(mutex_);
    ProcessControlBlock& pcb = at(pid);
    const ProcessState before = pcb.state();
    try {
        fn(pcb);
    } catch (...) {
        // PCB operations are strongly exception-safe, but fn may have made
        // several calls before throwing; keep the active count consistent.
        onStateChange(before, pcb.state());
        throw;
    }
    onStateChange(before, pcb.state());
}

ProcessControlBlock ProcessManager::snapshot(Pid pid) const {
    std::shared_lock lock(mutex_);
    return at(pid);
}

std::vector<ProcessControlBlock> ProcessManager::snapshotAll() const {
    std::shared_lock lock(mutex_);
    std::vector<ProcessControlBlock> out;
    out.reserve(table_.size());
    for (const auto& [pid, pcb] : table_) out.push_back(pcb);
    return out;
}

std::vector<Pid> ProcessManager::pidsInState(ProcessState s) const {
    std::shared_lock lock(mutex_);
    std::vector<Pid> out;
    for (const auto& [pid, pcb] : table_) {
        if (pcb.state() == s) out.push_back(pid);
    }
    return out;
}

ProcessState ProcessManager::stateOf(Pid pid) const {
    std::shared_lock lock(mutex_);
    return at(pid).state();
}

bool ProcessManager::contains(Pid pid) const {
    std::shared_lock lock(mutex_);
    return table_.contains(pid);
}

std::size_t ProcessManager::size() const {
    std::shared_lock lock(mutex_);
    return table_.size();
}

std::size_t ProcessManager::activeCount() const {
    std::shared_lock lock(mutex_);
    return active_;
}

}  // namespace sched
