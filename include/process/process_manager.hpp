#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <deque>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <utility>
#include <vector>

#include "common/types.hpp"
#include "process/pcb.hpp"
#include "process/process_spec.hpp"
#include "process/process_state.hpp"

namespace sched {

/// What happens to live children when their parent is terminated.
enum class ChildPolicy : std::uint8_t {
    Cascade,  ///< kill the whole subtree (deepest descendants first)
    Orphan,   ///< detach the children; they keep running with no parent
};

/// Owns the process table: creation, PID assignment, admission, state
/// changes, parent/child links and termination.
///
/// Thread safety: all public members may be called concurrently.
/// A `std::shared_mutex` lets readers (snapshots, queries) proceed in
/// parallel while writers are exclusive. No reference into the table ever
/// escapes the lock: reads return copies, writes go through member functions
/// or `modify()`.
class ProcessManager {
public:
    struct Config {
        /// Degree of multiprogramming: maximum number of processes that may be
        /// READY, RUNNING or WAITING at once. `admit()` refuses beyond this.
        std::size_t maxActiveProcesses = std::numeric_limits<std::size_t>::max();
        /// Lock on every call (default). The single-threaded simulation engine
        /// turns this off: uncontended locking was ~25% of its run time.
        bool threadSafe = true;
    };

    ProcessManager() : ProcessManager(Config{}) {}
    explicit ProcessManager(Config config);

    ProcessManager(const ProcessManager&) = delete;
    ProcessManager& operator=(const ProcessManager&) = delete;

    /// Validate `spec`, assign the next PID and insert the process in NEW.
    /// If `spec.parent` is set the parent must exist and not be TERMINATED.
    Pid create(ProcessSpec spec);

    /// Long-term scheduling: NEW -> READY at `now` (>= arrival time).
    /// Returns false, leaving the process in NEW, when the multiprogramming
    /// limit is reached.
    bool admit(Pid pid, SimTime now);

    /// Any normal state change (see ProcessControlBlock::transitionTo).
    void transition(Pid pid, ProcessState to, SimTime now,
                    std::optional<CoreId> core = std::nullopt);

    /// Forced termination of `pid` and, depending on `policy`, its live
    /// descendants. Returns the PIDs terminated, in the order they were
    /// killed (descendants before ancestors). The terminated process is
    /// removed from its parent's child set.
    std::vector<Pid> terminate(Pid pid, SimTime now, ChildPolicy policy = ChildPolicy::Cascade);

    /// Run `fn` on the PCB under the exclusive lock (burst progress, priority
    /// changes, resource bookkeeping). `fn` must not call back into this
    /// ProcessManager (that would self-deadlock). State changes made inside
    /// `fn` are reflected in the active-process count.
    template <typename F>
    void modify(Pid pid, F&& fn) {
        auto lock = writeLock();
        ProcessControlBlock& pcb = at(pid);
        const ProcessState before = pcb.state();
        try {
            std::forward<F>(fn)(pcb);
        } catch (...) {
            // PCB operations are strongly exception-safe, but fn may have made
            // several calls before throwing; keep the active count consistent.
            onStateChange(before, pcb.state());
            throw;
        }
        onStateChange(before, pcb.state());
    }

    /// Run a read-only `fn(const ProcessControlBlock&)` under the shared lock
    /// and return its result. Avoids copying the whole PCB for small reads.
    /// `fn` must not call back into this ProcessManager.
    template <typename F>
    auto inspect(Pid pid, F&& fn) const -> decltype(fn(std::declval<const ProcessControlBlock&>())) {
        auto lock = readLock();
        return std::forward<F>(fn)(at(pid));
    }

    // ---- Queries (shared lock, return copies) -------------------------------
    [[nodiscard]] ProcessControlBlock snapshot(Pid pid) const;
    [[nodiscard]] std::vector<ProcessControlBlock> snapshotAll() const;  ///< ordered by PID
    [[nodiscard]] std::vector<Pid> pidsInState(ProcessState s) const;    ///< ordered by PID
    [[nodiscard]] ProcessState stateOf(Pid pid) const;
    [[nodiscard]] bool contains(Pid pid) const;
    [[nodiscard]] std::size_t size() const;
    [[nodiscard]] std::size_t activeCount() const;

    /// Lock-free counters, safe to poll from a monitoring thread.
    [[nodiscard]] std::uint64_t createdCount() const noexcept { return created_.load(std::memory_order_relaxed); }
    [[nodiscard]] std::uint64_t terminatedCount() const noexcept { return terminated_.load(std::memory_order_relaxed); }

private:
    [[nodiscard]] std::shared_lock<std::shared_mutex> readLock() const {
        return config_.threadSafe ? std::shared_lock(mutex_) : std::shared_lock(mutex_, std::defer_lock);
    }
    [[nodiscard]] std::unique_lock<std::shared_mutex> writeLock() const {
        return config_.threadSafe ? std::unique_lock(mutex_) : std::unique_lock(mutex_, std::defer_lock);
    }
    ProcessControlBlock& at(Pid pid);              // caller holds the lock
    const ProcessControlBlock& at(Pid pid) const;  // caller holds the lock
    void onStateChange(ProcessState from, ProcessState to) noexcept;  // caller holds unique lock
    void collectSubtree(Pid pid, std::vector<Pid>& postOrder) const;  // caller holds the lock

    const Config config_;
    mutable std::shared_mutex mutex_;
    /// PIDs are dense (1, 2, 3, ...) and never reused or erased, so the PCB of
    /// PID p lives at index p-1: O(1) lookup, iteration in PID order, and
    /// std::deque keeps references stable as the table grows.
    std::deque<ProcessControlBlock> table_;
    Pid nextPid_ = 1;                            // guarded by mutex_
    std::size_t active_ = 0;                     // guarded by mutex_

    std::atomic<std::uint64_t> created_{0};
    std::atomic<std::uint64_t> terminated_{0};
};

}  // namespace sched
