#include "memory/memory_manager.hpp"

#include <algorithm>
#include <string>

#include "common/errors.hpp"

namespace sched {

MemoryManager::MemoryManager(MemoryKb capacity) : capacity_(capacity) {
    if (capacity_ < 0) throw InvalidOperation("memory capacity must be >= 0");
}

MemoryKb MemoryManager::available() const noexcept { return unlimited() ? -1 : capacity_ - used_; }

bool MemoryManager::fits(MemoryKb amount) const noexcept { return unlimited() || used_ + amount <= capacity_; }

bool MemoryManager::allocate(Pid pid, MemoryKb amount) {
    if (amount < 0) throw InvalidOperation("negative memory request");
    if (owners_.contains(pid)) throw InvalidOperation("PID " + std::to_string(pid) + " already has memory");
    if (!fits(amount)) return false;
    owners_[pid] = amount;
    used_ += amount;
    peak_ = std::max(peak_, used_);
    return true;
}

void MemoryManager::release(Pid pid) {
    const auto it = owners_.find(pid);
    if (it == owners_.end()) return;
    used_ -= it->second;
    owners_.erase(it);
}

MemoryKb MemoryManager::allocatedTo(Pid pid) const {
    const auto it = owners_.find(pid);
    return it == owners_.end() ? 0 : it->second;
}

}  // namespace sched
