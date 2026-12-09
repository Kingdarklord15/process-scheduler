#pragma once

#include <deque>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "resources/resource_types.hpp"

namespace sched {

/// Multi-instance resource types with allocation bookkeeping and wait queues.
///
/// Requests are all-or-nothing. Unsatisfiable requests wait in one global FIFO
/// queue. On every release the queue is scanned in order and each request
/// that can now be met is granted. A big request therefore does not block
/// smaller ones behind it (no head-of-line blocking), at the cost of possible
/// starvation of the big one.
///
/// With Banker's avoidance, a request is granted only if the resulting state
/// is safe with respect to each process's declared maximum claim; otherwise
/// it waits even though the instances are free.
class ResourceManager {
public:
    enum class Avoidance : std::uint8_t { None, Banker };
    enum class Outcome : std::uint8_t { Granted, Waiting };

    ResourceId addType(std::string name, std::int32_t instances);
    void setAvoidance(Avoidance a) noexcept { avoidance_ = a; }
    [[nodiscard]] Avoidance avoidance() const noexcept { return avoidance_; }

    /// Maximum claim (Banker's). Must not exceed the totals.
    void declareMax(Pid pid, ResourceVector max);

    /// Request `count` instances of `r`. Throws on impossible requests
    /// (more than exist, or beyond the declared claim) and when `pid` already
    /// has a pending request.
    Outcome request(Pid pid, ResourceId r, std::int32_t count);
    Outcome request(Pid pid, const ResourceVector& req);

    /// Release instances; returns the PIDs whose pending requests were granted
    /// as a result, in grant order.
    std::vector<Pid> release(Pid pid, ResourceId r, std::int32_t count);
    /// Release everything `pid` holds and drop its pending request and claim.
    std::vector<Pid> releaseAll(Pid pid);
    /// Deadlock recovery by preemption: take everything `pid` holds; its
    /// pending request grows to (held + requested), so it must later get it
    /// all back at once. Returns PIDs granted as a result.
    std::vector<Pid> preemptAll(Pid pid);

    [[nodiscard]] std::size_t typeCount() const noexcept { return total_.size(); }
    [[nodiscard]] const std::string& name(ResourceId r) const { return names_.at(static_cast<std::size_t>(r)); }
    [[nodiscard]] const ResourceVector& total() const noexcept { return total_; }
    [[nodiscard]] const ResourceVector& available() const noexcept { return available_; }
    [[nodiscard]] ResourceVector allocationOf(Pid pid) const;
    [[nodiscard]] std::optional<ResourceVector> pendingRequestOf(Pid pid) const;
    [[nodiscard]] bool holdsAny(Pid pid) const;
    /// PIDs currently holding at least one instance of `r`.
    [[nodiscard]] std::vector<Pid> holdersOf(ResourceId r) const;
    [[nodiscard]] ResourceState snapshot() const;

private:
    void checkId(ResourceId r) const;
    [[nodiscard]] bool canGrant(Pid pid, const ResourceVector& req) const;
    void grant(Pid pid, const ResourceVector& req);
    std::vector<Pid> grantWaiters();

    std::vector<std::string> names_;
    ResourceVector total_;
    ResourceVector available_;
    std::map<Pid, ResourceVector> allocation_;
    std::map<Pid, ResourceVector> maximum_;
    std::deque<std::pair<Pid, ResourceVector>> waiting_;
    Avoidance avoidance_ = Avoidance::None;
};

}  // namespace sched
