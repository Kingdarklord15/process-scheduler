#include "process/burst.hpp"

#include <limits>

#include "common/errors.hpp"

namespace sched {

BurstSequence::BurstSequence(std::vector<Burst> bursts) : bursts_(std::move(bursts)) {
    if (bursts_.empty()) {
        throw InvalidProcessSpec("burst sequence must contain at least one CPU burst");
    }
    if (bursts_.front().type != BurstType::Cpu || bursts_.back().type != BurstType::Cpu) {
        throw InvalidProcessSpec("burst sequence must start and end with a CPU burst");
    }
    for (std::size_t i = 0; i < bursts_.size(); ++i) {
        const Burst& b = bursts_[i];
        const BurstType expected = (i % 2 == 0) ? BurstType::Cpu : BurstType::Io;
        if (b.type != expected) {
            throw InvalidProcessSpec("burst " + std::to_string(i) +
                                     ": CPU and I/O bursts must alternate");
        }
        if (b.duration <= 0) {
            throw InvalidProcessSpec("burst " + std::to_string(i) + " has non-positive duration " +
                                     std::to_string(b.duration) +
                                     " (zero-length bursts are not allowed)");
        }
        SimTime& total = (b.type == BurstType::Cpu) ? totalCpu_ : totalIo_;
        if (total > std::numeric_limits<SimTime>::max() - b.duration) {
            throw InvalidProcessSpec("total burst time overflows SimTime");
        }
        total += b.duration;
    }
}

BurstSequence BurstSequence::alternating(std::initializer_list<SimTime> durations) {
    return alternating(std::vector<SimTime>(durations));
}

BurstSequence BurstSequence::alternating(const std::vector<SimTime>& durations) {
    std::vector<Burst> out;
    out.reserve(durations.size());
    for (std::size_t i = 0; i < durations.size(); ++i) {
        out.push_back(Burst{(i % 2 == 0) ? BurstType::Cpu : BurstType::Io, durations[i]});
    }
    return BurstSequence(std::move(out));
}

BurstSequence BurstSequence::cpuOnly(SimTime duration) {
    return BurstSequence({Burst{BurstType::Cpu, duration}});
}

std::string BurstSequence::toString() const {
    std::string s;
    for (const Burst& b : bursts_) {
        if (!s.empty()) s += ' ';
        s += (b.type == BurstType::Cpu) ? "CPU" : "IO";
        s += std::to_string(b.duration);
    }
    return s;
}

}  // namespace sched
