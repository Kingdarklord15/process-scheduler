#pragma once

#include <compare>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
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
        if (index_.contains(pid)) {
            throw InvalidOperation("PID " + std::to_string(pid) + " is already in the ready set");
        }
        auto [it, ok] = set_.insert(Entry{key, nextSeq_++, pid});
        index_.emplace(pid, it);
    }

    [[nodiscard]] std::optional<Pid> front() const {
        if (set_.empty()) return std::nullopt;
        return set_.begin()->pid;
    }

    std::optional<Pid> popFront() {
        if (set_.empty()) return std::nullopt;
        const Pid pid = set_.begin()->pid;
        index_.erase(pid);
        set_.erase(set_.begin());
        return pid;
    }

    bool erase(Pid pid) {
        const auto it = index_.find(pid);
        if (it == index_.end()) return false;
        set_.erase(it->second);
        index_.erase(it);
        return true;
    }

    /// Change a member's key, keeping its original sequence number (so aging
    /// does not lose its place among equals).
    void rekey(Pid pid, Key key) {
        const auto it = index_.find(pid);
        if (it == index_.end()) {
            throw InvalidOperation("PID " + std::to_string(pid) + " is not in the ready set");
        }
        Entry e = *it->second;
        set_.erase(it->second);
        e.key = key;
        it->second = set_.insert(e).first;
    }

    [[nodiscard]] const Key& keyOf(Pid pid) const { return index_.at(pid)->key; }
    [[nodiscard]] bool contains(Pid pid) const { return index_.contains(pid); }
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

    std::set<Entry> set_;
    std::unordered_map<Pid, typename std::set<Entry>::iterator> index_;
    std::uint64_t nextSeq_ = 0;
};

}  // namespace sched
