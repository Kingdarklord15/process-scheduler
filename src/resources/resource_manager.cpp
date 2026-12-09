#include "resources/resource_manager.hpp"

#include <algorithm>

#include "common/errors.hpp"
#include "resources/deadlock.hpp"

namespace sched {

ResourceId ResourceManager::addType(std::string name, std::int32_t instances) {
    if (instances <= 0) throw InvalidOperation("resource '" + name + "' needs at least one instance");
    if (!allocation_.empty() || !waiting_.empty()) throw InvalidOperation("add resource types before use");
    names_.push_back(std::move(name));
    total_.push_back(instances);
    available_.push_back(instances);
    for (auto& [pid, m] : maximum_) m.push_back(0);
    return static_cast<ResourceId>(total_.size() - 1);
}

void ResourceManager::checkId(ResourceId r) const {
    if (r < 0 || static_cast<std::size_t>(r) >= total_.size()) {
        throw InvalidOperation("unknown resource id " + std::to_string(r));
    }
}

void ResourceManager::declareMax(Pid pid, ResourceVector max) {
    if (max.size() != total_.size()) throw InvalidOperation("claim vector has the wrong size");
    if (!lessOrEqual(max, total_)) {
        throw InvalidOperation("PID " + std::to_string(pid) + " claims more than exists");
    }
    for (auto v : max) {
        if (v < 0) throw InvalidOperation("negative claim");
    }
    maximum_[pid] = std::move(max);
}

ResourceVector ResourceManager::allocationOf(Pid pid) const {
    const auto it = allocation_.find(pid);
    return it == allocation_.end() ? ResourceVector(total_.size(), 0) : it->second;
}

std::optional<ResourceVector> ResourceManager::pendingRequestOf(Pid pid) const {
    for (const auto& [p, req] : waiting_) {
        if (p == pid) return req;
    }
    return std::nullopt;
}

bool ResourceManager::holdsAny(Pid pid) const { return allocation_.contains(pid); }

std::vector<Pid> ResourceManager::holdersOf(ResourceId r) const {
    checkId(r);
    std::vector<Pid> out;
    for (const auto& [pid, a] : allocation_) {
        if (a[static_cast<std::size_t>(r)] > 0) out.push_back(pid);
    }
    return out;
}

ResourceState ResourceManager::snapshot() const {
    ResourceState s;
    s.names = names_;
    s.total = total_;
    s.available = available_;
    s.allocation = allocation_;
    for (const auto& [pid, req] : waiting_) s.request[pid] = req;
    s.maximum = maximum_;
    return s;
}

bool ResourceManager::canGrant(Pid pid, const ResourceVector& req) const {
    if (!lessOrEqual(req, available_)) return false;
    if (avoidance_ == Avoidance::Banker) return bankersRequestIsSafe(snapshot(), pid, req);
    return true;
}

void ResourceManager::grant(Pid pid, const ResourceVector& req) {
    auto& a = allocation_.try_emplace(pid, ResourceVector(total_.size(), 0)).first->second;
    for (std::size_t i = 0; i < req.size(); ++i) {
        available_[i] -= req[i];
        a[i] += req[i];
    }
}

ResourceManager::Outcome ResourceManager::request(Pid pid, ResourceId r, std::int32_t count) {
    checkId(r);
    ResourceVector req(total_.size(), 0);
    req[static_cast<std::size_t>(r)] = count;
    return request(pid, req);
}

ResourceManager::Outcome ResourceManager::request(Pid pid, const ResourceVector& req) {
    if (req.size() != total_.size()) throw InvalidOperation("request vector has the wrong size");
    if (pendingRequestOf(pid)) throw InvalidOperation("PID " + std::to_string(pid) + " already waits for resources");
    const ResourceVector held = allocationOf(pid);
    for (std::size_t i = 0; i < req.size(); ++i) {
        if (req[i] < 0) throw InvalidOperation("negative request");
        if (held[i] + req[i] > total_[i]) {
            throw InvalidOperation("PID " + std::to_string(pid) + " requests more " + names_[i] + " than exist");
        }
    }
    if (avoidance_ == Avoidance::Banker) {
        const auto m = maximum_.find(pid);
        if (m == maximum_.end()) throw InvalidOperation("Banker's: PID " + std::to_string(pid) + " declared no claim");
        for (std::size_t i = 0; i < req.size(); ++i) {
            if (held[i] + req[i] > m->second[i]) {
                throw InvalidOperation("Banker's: PID " + std::to_string(pid) + " exceeds its claim on " + names_[i]);
            }
        }
    }
    if (canGrant(pid, req)) {
        grant(pid, req);
        return Outcome::Granted;
    }
    waiting_.emplace_back(pid, req);
    return Outcome::Waiting;
}

std::vector<Pid> ResourceManager::grantWaiters() {
    std::vector<Pid> granted;
    for (bool progress = true; progress;) {
        progress = false;
        for (auto it = waiting_.begin(); it != waiting_.end(); ++it) {
            if (!canGrant(it->first, it->second)) continue;
            grant(it->first, it->second);
            granted.push_back(it->first);
            waiting_.erase(it);
            progress = true;  // a grant can make another (Banker's) safe: rescan
            break;
        }
    }
    return granted;
}

std::vector<Pid> ResourceManager::release(Pid pid, ResourceId r, std::int32_t count) {
    checkId(r);
    const auto it = allocation_.find(pid);
    const auto i = static_cast<std::size_t>(r);
    if (count <= 0 || it == allocation_.end() || it->second[i] < count) {
        throw InvalidOperation("PID " + std::to_string(pid) + " releases " + std::to_string(count) + " " +
                               names_[i] + " it does not hold");
    }
    it->second[i] -= count;
    available_[i] += count;
    if (isZero(it->second)) allocation_.erase(it);
    return grantWaiters();
}

std::vector<Pid> ResourceManager::releaseAll(Pid pid) {
    waiting_.erase(std::remove_if(waiting_.begin(), waiting_.end(), [pid](const auto& w) { return w.first == pid; }),
                   waiting_.end());
    maximum_.erase(pid);
    if (const auto it = allocation_.find(pid); it != allocation_.end()) {
        for (std::size_t i = 0; i < total_.size(); ++i) available_[i] += it->second[i];
        allocation_.erase(it);
    }
    return grantWaiters();
}

std::vector<Pid> ResourceManager::preemptAll(Pid pid) {
    const auto it = allocation_.find(pid);
    if (it == allocation_.end()) return {};
    ResourceVector held = it->second;
    for (std::size_t i = 0; i < total_.size(); ++i) available_[i] += held[i];
    allocation_.erase(it);
    bool found = false;
    for (auto& [p, req] : waiting_) {
        if (p != pid) continue;
        for (std::size_t i = 0; i < req.size(); ++i) req[i] += held[i];
        found = true;
    }
    if (!found) waiting_.emplace_back(pid, held);
    // The victim goes to the back of the queue so others get the resources.
    auto w = std::find_if(waiting_.begin(), waiting_.end(), [pid](const auto& x) { return x.first == pid; });
    auto entry = *w;
    waiting_.erase(w);
    waiting_.push_back(entry);
    return grantWaiters();
}

}  // namespace sched
