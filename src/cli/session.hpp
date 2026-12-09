#pragma once

#include <filesystem>
#include <string>
#include <utility>
#include <vector>

#include "events/simulation_engine.hpp"
#include "process/process_spec.hpp"

namespace sched::cli {

/// Workload and settings persisted between CLI invocations in a small text
/// file (one record per line), so `scheduler create ...` followed by
/// `scheduler run` works across separate commands.
struct Session {
    int cores = 1;
    SimTime switchCost = 0;
    bool chargeInitialDispatch = true;
    std::string algorithm = "fcfs";  ///< policy spec, see makePolicy()
    bool perCore = false;
    bool steal = false;
    SimTime balance = 0;
    MemoryKb memory = 0;
    DeadlockHandling deadlock = DeadlockHandling::Detect;
    bool inheritance = false;
    SimTime starvation = 0;
    std::vector<std::pair<std::string, std::int32_t>> resources;
    std::vector<ProcessSpec> processes;

    static Session load(const std::filesystem::path& file);  ///< missing file -> defaults
    void save(const std::filesystem::path& file) const;

    [[nodiscard]] EngineConfig engineConfig() const;
    /// Policy spec including the per-core wrapper when enabled.
    [[nodiscard]] std::string effectivePolicy() const;
    [[nodiscard]] ResourceId resourceId(const std::string& name) const;
};

[[nodiscard]] std::string toString(DeadlockHandling h);
[[nodiscard]] DeadlockHandling parseDeadlockHandling(const std::string& s);

}  // namespace sched::cli
