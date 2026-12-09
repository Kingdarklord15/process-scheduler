#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>

#include "metrics/simulation_result.hpp"
#include "process/process_manager.hpp"

namespace sched {

/// Reusable barrier built from a mutex and a condition variable. The last
/// thread to arrive runs `onCompletion` while the others are still blocked,
/// then releases everyone (a new generation starts).
class CyclicBarrier {
public:
    CyclicBarrier(std::size_t parties, std::function<void()> onCompletion);
    void arriveAndWait();

private:
    std::mutex mutex_;
    std::condition_variable cv_;
    const std::size_t parties_;
    std::size_t waiting_ = 0;
    std::uint64_t generation_ = 0;
    std::function<void()> onCompletion_;
};

/// Multi-producer / multi-consumer FIFO protected by a mutex. Consumers use
/// `tryPop` so a worker never blocks inside a tick (blocking would stall the
/// barrier); the condition variable serves `waitPop` users.
template <typename T>
class ConcurrentQueue {
public:
    void push(T v) {
        {
            std::lock_guard lock(mutex_);
            items_.push_back(std::move(v));
        }
        cv_.notify_one();
    }
    std::optional<T> tryPop() {
        std::lock_guard lock(mutex_);
        if (items_.empty()) return std::nullopt;
        T v = std::move(items_.front());
        items_.pop_front();
        return v;
    }
    template <typename Pred>
    std::optional<T> waitPop(Pred stop) {
        std::unique_lock lock(mutex_);
        cv_.wait(lock, [&] { return !items_.empty() || stop(); });
        if (items_.empty()) return std::nullopt;
        T v = std::move(items_.front());
        items_.pop_front();
        return v;
    }
    void notifyAll() { cv_.notify_all(); }
    [[nodiscard]] std::size_t size() const {
        std::lock_guard lock(mutex_);
        return items_.size();
    }

private:
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<T> items_;
};

/// Concurrent execution mode: one real `std::thread` per simulated core runs
/// a round-robin schedule in lock-step ticks.
///
/// Each tick, every worker independently takes a process from the shared
/// ready queue (if it has none), executes one tick of it through the
/// thread-safe ProcessManager, and records what must happen at the end of
/// the tick (re-queue, block for I/O, exit) in a mutex-protected outbox. A
/// `CyclicBarrier` ends the tick; its completion step advances the clock and
/// applies the outbox, I/O completions and arrivals.
///
/// Which worker gets which process depends on the host OS's thread
/// scheduling, so schedules are NOT repeatable. That is the point of this
/// mode: it exercises real synchronization (run it under ThreadSanitizer).
/// Use the deterministic SimulationEngine for algorithm comparisons.
class ConcurrentExecutor {
public:
    struct Config {
        int cores = 2;
        SimTime quantum = 4;
        SimTime maxTicks = 10'000'000;
    };

    explicit ConcurrentExecutor(Config config);
    Pid addProcess(ProcessSpec spec);
    SimulationResult run();

    [[nodiscard]] const ProcessManager& processes() const noexcept { return pm_; }

private:
    struct Outbox {
        enum class Kind : std::uint8_t { Requeue, Block, Exit };
        Kind kind;
        Pid pid;
        SimTime ioEnd = 0;
    };
    struct WorkerStats {
        SimTime busy = 0;
        std::vector<GanttSlice> gantt;
    };

    void worker(CoreId core, WorkerStats& stats);
    void endOfTick();  // runs inside the barrier, single-threaded

    Config config_;
    ProcessManager pm_;
    ConcurrentQueue<Pid> ready_;
    std::mutex outboxMutex_;
    std::vector<Outbox> outbox_;
    std::vector<std::pair<SimTime, Pid>> ioPending_;  // touched only in endOfTick
    std::vector<std::pair<SimTime, Pid>> arrivals_;   // sorted; touched only in endOfTick
    std::size_t nextArrival_ = 0;
    std::atomic<SimTime> now_{0};
    std::atomic<bool> stop_{false};
    std::atomic<std::size_t> completed_{0};
    std::atomic<std::uint64_t> dispatches_{0};
    std::unique_ptr<CyclicBarrier> barrier_;
    bool ran_ = false;
};

}  // namespace sched
