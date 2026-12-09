#include "cpu/concurrent_executor.hpp"

#include <algorithm>
#include <thread>

#include "common/errors.hpp"
#include "metrics/metrics.hpp"

namespace sched {

// ---- CyclicBarrier ------------------------------------------------------------

CyclicBarrier::CyclicBarrier(std::size_t parties, std::function<void()> onCompletion)
    : parties_(parties), onCompletion_(std::move(onCompletion)) {
    if (parties_ == 0) throw InvalidOperation("barrier needs at least one party");
}

void CyclicBarrier::arriveAndWait() {
    std::unique_lock lock(mutex_);
    const std::uint64_t gen = generation_;
    if (++waiting_ == parties_) {
        if (onCompletion_) onCompletion_();  // everyone else is blocked here
        waiting_ = 0;
        ++generation_;
        lock.unlock();
        cv_.notify_all();
        return;
    }
    cv_.wait(lock, [&] { return generation_ != gen; });
}

// ---- ConcurrentExecutor ----------------------------------------------------------

ConcurrentExecutor::ConcurrentExecutor(Config config) : config_(config) {
    if (config_.cores < 1) throw InvalidOperation("at least one core is required");
    if (config_.quantum < 1) throw InvalidOperation("quantum must be >= 1");
}

Pid ConcurrentExecutor::addProcess(ProcessSpec spec) {
    if (ran_) throw InvalidOperation("cannot add processes after run()");
    return pm_.create(std::move(spec));
}

void ConcurrentExecutor::worker(CoreId core, WorkerStats& stats) {
    std::optional<Pid> current;
    SimTime sliceLeft = 0;
    while (!stop_.load(std::memory_order_acquire)) {
        const SimTime t = now_.load(std::memory_order_acquire);
        if (!current) {
            current = ready_.tryPop();  // a process is popped by exactly one worker
            if (current) {
                pm_.transition(*current, ProcessState::Running, t, core);
                sliceLeft = config_.quantum;
                dispatches_.fetch_add(1, std::memory_order_relaxed);
            }
        }
        if (current) {
            bool burstDone = false;
            bool allDone = false;
            SimTime ioLen = 0;
            pm_.modify(*current, [&](ProcessControlBlock& p) {
                burstDone = p.runFor(1);
                allDone = p.allBurstsComplete();
                if (burstDone && !allDone) ioLen = p.remainingInCurrentBurst();
            });
            ++stats.busy;
            auto& g = stats.gantt;
            if (!g.empty() && g.back().pid == *current && g.back().end == t) {
                g.back().end = t + 1;
            } else {
                g.push_back(GanttSlice{core, GanttSlice::Kind::Run, *current, t, t + 1});
            }
            std::optional<Outbox> out;
            if (burstDone) {
                out = allDone ? Outbox{Outbox::Kind::Exit, *current, 0}
                              : Outbox{Outbox::Kind::Block, *current, t + 1 + ioLen};
            } else if (--sliceLeft == 0) {
                out = Outbox{Outbox::Kind::Requeue, *current, 0};
            }
            if (out) {
                std::lock_guard lock(outboxMutex_);
                outbox_.push_back(*out);
                current.reset();
            }
        }
        barrier_->arriveAndWait();
    }
}

void ConcurrentExecutor::endOfTick() {
    const SimTime t = now_.load(std::memory_order_relaxed) + 1;
    // Apply worker results in PID order so the queue order within a tick does
    // not depend on which thread finished first.
    std::vector<Outbox> out;
    {
        std::lock_guard lock(outboxMutex_);
        out.swap(outbox_);
    }
    std::sort(out.begin(), out.end(), [](const Outbox& a, const Outbox& b) { return a.pid < b.pid; });
    std::vector<Pid> requeue;
    for (const Outbox& o : out) {
        switch (o.kind) {
            case Outbox::Kind::Exit:
                pm_.transition(o.pid, ProcessState::Terminated, t);
                completed_.fetch_add(1, std::memory_order_relaxed);
                break;
            case Outbox::Kind::Block:
                pm_.transition(o.pid, ProcessState::Waiting, t);
                ioPending_.emplace_back(o.ioEnd, o.pid);
                break;
            case Outbox::Kind::Requeue:
                pm_.transition(o.pid, ProcessState::Ready, t);
                requeue.push_back(o.pid);
                break;
        }
    }
    // I/O completions, then arrivals, then expired quanta (same rule as the
    // deterministic engine).
    // Equal completion times: first blocked, first served (as in the engine).
    std::stable_sort(ioPending_.begin(), ioPending_.end(),
                     [](const auto& x, const auto& y) { return x.first < y.first; });
    std::size_t done = 0;
    while (done < ioPending_.size() && ioPending_[done].first <= t) {
        const Pid pid = ioPending_[done].second;
        pm_.modify(pid, [t](ProcessControlBlock& p) {
            p.completeIoBurst(t);
            p.transitionTo(ProcessState::Ready, t);
        });
        ready_.push(pid);
        ++done;
    }
    ioPending_.erase(ioPending_.begin(), ioPending_.begin() + static_cast<std::ptrdiff_t>(done));
    while (nextArrival_ < arrivals_.size() && arrivals_[nextArrival_].first <= t) {
        pm_.admit(arrivals_[nextArrival_].second, t);
        ready_.push(arrivals_[nextArrival_].second);
        ++nextArrival_;
    }
    for (Pid pid : requeue) ready_.push(pid);

    now_.store(t, std::memory_order_release);
    if (completed_.load(std::memory_order_relaxed) == pm_.size() || t >= config_.maxTicks) {
        stop_.store(true, std::memory_order_release);
    }
}

SimulationResult ConcurrentExecutor::run() {
    if (ran_) throw InvalidOperation("run() may only be called once");
    ran_ = true;
    SimulationResult r;
    r.algorithm = "Concurrent RR(q=" + std::to_string(config_.quantum) + ")";
    r.cores = config_.cores;
    if (pm_.size() == 0) return r;

    for (const auto& p : pm_.snapshotAll()) arrivals_.emplace_back(p.arrivalTime(), p.pid());
    std::sort(arrivals_.begin(), arrivals_.end());
    // Admit time-0 arrivals before the threads start.
    while (nextArrival_ < arrivals_.size() && arrivals_[nextArrival_].first == 0) {
        pm_.admit(arrivals_[nextArrival_].second, 0);
        ready_.push(arrivals_[nextArrival_].second);
        ++nextArrival_;
    }

    barrier_ = std::make_unique<CyclicBarrier>(static_cast<std::size_t>(config_.cores), [this] { endOfTick(); });
    std::vector<WorkerStats> stats(static_cast<std::size_t>(config_.cores));
    {
        std::vector<std::jthread> threads;
        for (int c = 0; c < config_.cores; ++c) {
            threads.emplace_back([this, c, &stats] { worker(c, stats[static_cast<std::size_t>(c)]); });
        }
    }  // join

    if (completed_.load() != pm_.size()) {
        throw InvalidOperation("concurrent run hit maxTicks before all processes finished");
    }
    SimTime makespan = 0;
    for (const auto& p : pm_.snapshotAll()) {
        ProcessResult pr{};
        pr.pid = p.pid();
        pr.name = p.name();
        pr.category = p.category();
        pr.arrival = p.arrivalTime();
        pr.priority = p.basePriority();
        pr.totalCpu = p.totalCpuTime();
        pr.totalIo = p.totalIoTime();
        pr.completion = *p.completionTime();
        pr.firstRun = *p.firstRunTime();
        pr.turnaround = *p.turnaroundTime();
        pr.waiting = *p.waitingTime();
        pr.response = *p.responseTime();
        pr.readyTime = p.readyQueueTime();
        pr.dispatches = p.dispatchCount();
        pr.preemptions = p.preemptionCount();
        pr.migrations = p.migrationCount();
        makespan = std::max(makespan, pr.completion);
        r.processes.push_back(std::move(pr));
    }
    for (int c = 0; c < config_.cores; ++c) {
        const auto& s = stats[static_cast<std::size_t>(c)];
        r.coreStats.push_back(CoreResult{c, s.busy, 0, makespan - s.busy,
                                         makespan ? 100.0 * static_cast<double>(s.busy) / static_cast<double>(makespan) : 0});
        r.gantt.insert(r.gantt.end(), s.gantt.begin(), s.gantt.end());
    }
    std::sort(r.gantt.begin(), r.gantt.end(),
              [](const GanttSlice& a, const GanttSlice& b) { return a.start != b.start ? a.start < b.start : a.core < b.core; });
    r.summary = summarize(r.processes, r.coreStats, makespan);
    return r;
}

}  // namespace sched
