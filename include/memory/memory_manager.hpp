#pragma once

#include <map>

#include "common/types.hpp"

namespace sched {

/// Simulated physical memory as a single capacity counter. A process's
/// declared requirement is reserved at admission and returned at exit.
/// Placement and fragmentation are not modelled (no address space).
class MemoryManager {
public:
    explicit MemoryManager(MemoryKb capacity = 0);  ///< 0 = unlimited

    [[nodiscard]] bool unlimited() const noexcept { return capacity_ == 0; }
    [[nodiscard]] MemoryKb capacity() const noexcept { return capacity_; }
    [[nodiscard]] MemoryKb used() const noexcept { return used_; }
    [[nodiscard]] MemoryKb available() const noexcept;
    [[nodiscard]] MemoryKb peakUsed() const noexcept { return peak_; }
    [[nodiscard]] bool fits(MemoryKb amount) const noexcept;

    /// Reserve; returns false (and changes nothing) if it does not fit.
    bool allocate(Pid pid, MemoryKb amount);
    /// Return a process's reservation (no-op if it has none).
    void release(Pid pid);
    [[nodiscard]] MemoryKb allocatedTo(Pid pid) const;

private:
    MemoryKb capacity_;
    MemoryKb used_ = 0;
    MemoryKb peak_ = 0;
    std::map<Pid, MemoryKb> owners_;
};

}  // namespace sched
