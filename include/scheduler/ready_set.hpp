#pragma once

#include <compare>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <algorithm>
#include <vector>

#include "common/errors.hpp"
#include "common/types.hpp"

namespace sched {

/// Ready set ordered by (key, insertion sequence). The sequence number makes
/// the order total and FIFO among equal keys, which is what every policy's
/// tie-breaking rule needs ("earlier in the ready queue wins").
///
/// O(log n) insert, pop, erase and re-key. With a constant key it is a FIFO.
template <typename Key>
class ReadySet {
public:
    void insert(Pid pid, Key key) {
        if (pid < 0) throw InvalidOperation("negative PID");
        const auto i = static_cast<std::size_t>(pid);
        if (i >= index_.size()) index_.resize(std::max(i + 1, index_.size() * 2));
        if (index_[i]) {
            throw InvalidOperation("PID " + std::to_string(pid) + " is already in the ready set");
        }
        index_[i] = set_.insert(Entry{key, nextSeq_++, pid}).first;
    }

    [[nodiscard]] std::optional<Pid> front() const {
        if (set_.empty()) return std::nullopt;
        return set_.begin()->pid;
    }

    std::optional<Pid> popFront() {
        if (set_.empty()) return std::nullopt;
        const Pid pid = set_.begin()->pid;
        index_[static_cast<std::size_t>(pid)].reset();
        set_.erase(set_.begin());
        return pid;
    }

    bool erase(Pid pid) {
        auto* slot = find(pid);
        if (!slot) return false;
        set_.erase(**slot);
        slot->reset();
        return true;
    }

    /// Change a member's key, keeping its original sequence number (so aging
    /// does not lose its place among equals).
    void rekey(Pid pid, Key key) {
        auto* slot = find(pid);
        if (!slot) throw InvalidOperation("PID " + std::to_string(pid) + " is not in the ready set");
        Entry e = ***slot;
        set_.erase(**slot);
        e.key = key;
        *slot = set_.insert(e).first;
    }

    /// Move every member of `other` to the back of this set, in `other`'s
    /// order and with key `key`. Re-links the existing tree nodes (no
    /// allocation) and appends with an end hint (amortised O(1) each).
    void absorb(ReadySet& other, Key key) {
        while (!other.set_.empty()) {
            auto node = other.set_.extract(other.set_.begin());
            const Pid pid = node.value().pid;
            other.index_[static_cast<std::size_t>(pid)].reset();
            node.value().key = key;
            node.value().seq = nextSeq_++;
            const auto i = static_cast<std::size_t>(pid);
            if (i >= index_.size()) index_.resize(std::max(i + 1, index_.size() * 2));
            index_[i] = set_.insert(set_.end(), std::move(node));
        }
    }

    [[nodiscard]] const Key& keyOf(Pid pid) const {
        const auto* slot = find(pid);
        if (!slot) throw InvalidOperation("PID " + std::to_string(pid) + " is not in the ready set");
        return (*slot)->key;
    }
    [[nodiscard]] bool contains(Pid pid) const { return find(pid) != nullptr; }
    [[nodiscard]] bool empty() const noexcept { return set_.empty(); }
    [[nodiscard]] std::size_t size() const noexcept { return set_.size(); }

    [[nodiscard]] std::vector<Pid> order() const {
        std::vector<Pid> out;
        out.reserve(set_.size());
        for (const Entry& e : set_) out.push_back(e.pid);
        return out;
    }

    template <typename F>
    void forEach(F&& fn) const {
        for (const Entry& e : set_) fn(e.pid, e.key);
    }

private:
    struct Entry {
        Key key;
        std::uint64_t seq;
        Pid pid;
        auto operator<=>(const Entry& o) const {
            if (auto c = key <=> o.key; c != 0) return c;
            return seq <=> o.seq;
        }
        bool operator==(const Entry& o) const { return key == o.key && seq == o.seq; }
    };

    using Iter = typename std::set<Entry>::iterator;
    using Slot = std::optional<Iter>;
    Slot* find(Pid pid) {
        const auto i = static_cast<std::size_t>(pid);
        return pid >= 0 && i < index_.size() && index_[i] ? &index_[i] : nullptr;
    }
    const Slot* find(Pid pid) const {
        const auto i = static_cast<std::size_t>(pid);
        return pid >= 0 && i < index_.size() && index_[i] ? &index_[i] : nullptr;
    }

    std::set<Entry> set_;
    std::vector<Slot> index_;  ///< indexed by PID (PIDs are small and dense)
    std::uint64_t nextSeq_ = 0;
};

}  // namespace sched
