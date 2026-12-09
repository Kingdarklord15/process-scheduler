#pragma once

#include <cstdint>
#include <optional>
#include <queue>
#include <vector>

#include "common/types.hpp"

namespace sched {

/// Kinds of discrete simulation events. A core's burst completion, quantum
/// expiry and context-switch completion are all delivered as `CoreWakeup`:
/// at a wake-up the engine inspects the core's state at that instant, so a
/// wake-up that has been overtaken (the process was preempted meanwhile) is
/// harmless and needs no cancellation.
enum class EventKind : std::uint8_t {
    CoreWakeup,
    IoCompletion,
    Arrival,
    PolicyTimer,  ///< aging / priority boost
};

struct Event {
    SimTime time;
    EventKind kind;
    std::uint64_t seq;  ///< insertion order: final, total tie-breaker
    Pid pid = 0;
    CoreId core = 0;
};

/// Min-heap of events by (time, seq). Within one instant the engine applies
/// events in a fixed phase order (see SimulationEngine), so heap order only
/// needs to be deterministic.
class EventQueue {
public:
    void push(SimTime time, EventKind kind, Pid pid = 0, CoreId core = 0) {
        heap_.push(Event{time, kind, nextSeq_++, pid, core});
    }
    [[nodiscard]] bool empty() const noexcept { return heap_.empty(); }
    [[nodiscard]] SimTime nextTime() const { return heap_.top().time; }
    Event pop() {
        Event e = heap_.top();
        heap_.pop();
        return e;
    }
    [[nodiscard]] std::size_t size() const noexcept { return heap_.size(); }

private:
    struct Later {
        bool operator()(const Event& a, const Event& b) const noexcept {
            if (a.time != b.time) return a.time > b.time;
            return a.seq > b.seq;
        }
    };
    std::priority_queue<Event, std::vector<Event>, Later> heap_;
    std::uint64_t nextSeq_ = 0;
};

}  // namespace sched
