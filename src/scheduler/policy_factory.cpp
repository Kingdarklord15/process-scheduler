#include "scheduler/policy_factory.hpp"

#include <charconv>
#include <sstream>

#include "common/errors.hpp"
#include "scheduler/fcfs.hpp"
#include "scheduler/mlfq.hpp"
#include "scheduler/multilevel_queue.hpp"
#include "scheduler/per_core.hpp"
#include "scheduler/priority.hpp"
#include "scheduler/round_robin.hpp"
#include "scheduler/shortest_job.hpp"

namespace sched {

namespace {

std::vector<std::string> split(const std::string& s, char sep) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : s) {
        if (c == sep) {
            out.push_back(cur);
            cur.clear();
        } else {
            cur += c;
        }
    }
    out.push_back(cur);
    return out;
}

SimTime number(const std::string& s, const std::string& spec) {
    SimTime v = 0;
    const auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
    if (ec != std::errc{} || ptr != s.data() + s.size()) {
        throw InvalidOperation("bad number '" + s + "' in policy spec '" + spec + "'");
    }
    return v;
}

}  // namespace

std::unique_ptr<IScheduler> makePolicy(const std::string& spec) {
    const auto parts = split(spec, ':');
    const std::string& kind = parts[0];
    auto option = [&](const std::string& key) -> std::optional<SimTime> {
        for (std::size_t i = 1; i < parts.size(); ++i) {
            if (parts[i].rfind(key + "=", 0) == 0) return number(parts[i].substr(key.size() + 1), spec);
        }
        return std::nullopt;
    };
    if (kind == "fcfs") return std::make_unique<FcfsScheduler>();
    if (kind == "sjf") return std::make_unique<ShortestJobScheduler>(false);
    if (kind == "srtf") return std::make_unique<ShortestJobScheduler>(true);
    if (kind == "rr") return std::make_unique<RoundRobinScheduler>(parts.size() > 1 ? number(parts[1], spec) : 4);
    if (kind == "priority" || kind == "priority-p") {
        PriorityScheduler::Config c;
        c.preemptive = kind == "priority-p";
        if (const auto a = option("aging")) c.agingInterval = *a;
        return std::make_unique<PriorityScheduler>(c);
    }
    if (kind == "mlfq") {
        MlfqScheduler::Config c;
        if (parts.size() > 1 && parts[1].find('=') == std::string::npos) {
            c.quanta.clear();
            for (const auto& q : split(parts[1], '/')) c.quanta.push_back(number(q, spec));
        }
        if (const auto b = option("boost")) c.boostInterval = *b;
        if (const auto a = option("aging")) c.agingThreshold = *a;
        return std::make_unique<MlfqScheduler>(c);
    }
    if (kind == "mlq") {
        std::vector<MultilevelQueueScheduler::Queue> q;
        q.push_back({"system", {"system"}, std::make_unique<RoundRobinScheduler>(2)});
        q.push_back({"interactive", {"interactive", "default"}, std::make_unique<RoundRobinScheduler>(8)});
        q.push_back({"batch", {"batch"}, std::make_unique<FcfsScheduler>()});
        return std::make_unique<MultilevelQueueScheduler>(std::move(q), MultilevelQueueScheduler::Config{});
    }
    if (kind == "percore") {
        if (parts.size() < 3) throw InvalidOperation("percore needs <cores>:<inner policy>");
        const int cores = static_cast<int>(number(parts[1], spec));
        bool steal = false;
        SimTime balance = 0;
        std::string inner;
        for (std::size_t i = 2; i < parts.size(); ++i) {
            if (parts[i] == "steal") {
                steal = true;
            } else if (parts[i].rfind("balance=", 0) == 0) {
                balance = number(parts[i].substr(8), spec);
            } else {
                inner += (inner.empty() ? "" : ":") + parts[i];
            }
        }
        (void)makePolicy(inner);  // validate once
        return std::make_unique<PerCoreScheduler>(PerCoreScheduler::Config{cores, steal, balance},
                                                  [inner] { return makePolicy(inner); });
    }
    throw InvalidOperation("unknown policy '" + spec + "' (try fcfs, sjf, srtf, rr:4, priority, priority-p, mlfq, mlq)");
}

std::vector<std::string> standardPolicySpecs() {
    return {"fcfs", "sjf", "srtf", "rr:4", "rr:16", "priority", "priority-p", "priority-p:aging=20",
            "mlfq:4/8/16:boost=200", "mlq"};
}

}  // namespace sched
