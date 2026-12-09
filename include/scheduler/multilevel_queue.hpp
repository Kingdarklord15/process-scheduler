#pragma once

#include <memory>
#include <string>
#include <map>
#include <string_view>
#include <vector>

#include "scheduler/scheduler.hpp"

namespace sched {

/// Multilevel Queue: processes are permanently assigned to one queue by their
/// `category`; each queue has its own scheduling policy; queues have fixed
/// priority (index 0 is highest). A lower queue only runs when every higher
/// queue is empty. With `preemptBetweenQueues`, a process arriving in a
/// higher queue takes the core from a process of a lower queue at once.
class MultilevelQueueScheduler final : public IScheduler {
public:
    struct Queue {
        std::string name;
        std::vector<std::string> categories;  ///< categories routed to this queue
        std::unique_ptr<IScheduler> policy;
    };
    struct Config {
        bool preemptBetweenQueues = true;
        /// Queue for categories not listed anywhere (default: the last queue).
        std::optional<std::size_t> defaultQueue;
    };

    MultilevelQueueScheduler(std::vector<Queue> queues, Config config);

    [[nodiscard]] std::string name() const override;
    [[nodiscard]] bool isPreemptive() const override;
    void enqueue(const ProcessView& p, ReadyReason why, SimTime now) override;
    std::optional<Pid> pickNext(CoreId core, SimTime now) override;
    [[nodiscard]] std::optional<Pid> peekNext() const override;
    [[nodiscard]] bool shouldPreempt(const ProcessView& running, const ProcessView& candidate) const override;
    [[nodiscard]] std::optional<SimTime> timeSlice(const ProcessView& p) const override;
    void onDispatched(const ProcessView& p, CoreId core, SimTime now) override;
    void onSliceExpired(const ProcessView& p, SimTime now) override;
    void onBlocked(const ProcessView& p, SimTime now) override;
    void onExit(Pid pid, SimTime now) override;
    [[nodiscard]] std::optional<SimTime> nextTimer(SimTime now) const override;
    std::vector<PriorityUpdate> onTimer(SimTime now) override;
    bool remove(Pid pid) override;
    [[nodiscard]] bool empty() const override;
    [[nodiscard]] std::size_t size() const override;
    [[nodiscard]] std::vector<Pid> readyOrder() const override;

    /// Index of the queue a category maps to.
    [[nodiscard]] std::size_t queueFor(std::string_view category) const;
    [[nodiscard]] std::size_t queueCount() const noexcept { return queues_.size(); }

private:
    std::vector<Queue> queues_;
    Config config_;
    std::map<std::string, std::size_t, std::less<>> routing_;  // transparent: find(string_view)
    std::size_t defaultQueue_;
};

}  // namespace sched
