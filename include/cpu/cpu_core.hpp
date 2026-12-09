#pragma once

#include <cstdint>
#include <optional>

#include "common/types.hpp"

namespace sched {

/// State of one simulated CPU core.
struct CpuCore {
    enum class Mode : std::uint8_t { Idle, Switching, Running };

    CoreId id = 0;
    Mode mode = Mode::Idle;
    std::optional<Pid> current;   ///< process being switched in or running
    std::optional<Pid> lastPid;   ///< last process whose context was on this core
    SimTime modeSince = 0;        ///< when the current mode began
    SimTime switchEnd = 0;        ///< valid while Switching
    std::optional<SimTime> sliceEnd;  ///< valid while Running with a quantum
    SimTime lastSync = 0;         ///< CPU time accounted up to here

    // accounting
    SimTime busyTicks = 0;
    SimTime switchTicks = 0;
};

}  // namespace sched
