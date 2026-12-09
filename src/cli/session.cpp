#include "session.hpp"

#include <fstream>
#include <sstream>
#include <stdexcept>

#include "scheduler/policy_factory.hpp"

namespace sched::cli {

std::string toString(DeadlockHandling h) {
    switch (h) {
        case DeadlockHandling::Detect: return "detect";
        case DeadlockHandling::Terminate: return "terminate";
        case DeadlockHandling::Preempt: return "preempt";
        case DeadlockHandling::Avoid: return "avoid";
    }
    return "detect";
}

DeadlockHandling parseDeadlockHandling(const std::string& s) {
    if (s == "detect") return DeadlockHandling::Detect;
    if (s == "terminate") return DeadlockHandling::Terminate;
    if (s == "preempt") return DeadlockHandling::Preempt;
    if (s == "avoid" || s == "banker") return DeadlockHandling::Avoid;
    throw std::invalid_argument("deadlock handling must be detect, terminate, preempt or avoid");
}

namespace {

std::string joinBursts(const BurstSequence& b) {
    std::string s;
    for (const auto& x : b.bursts()) s += (s.empty() ? "" : ",") + std::to_string(x.duration);
    return s;
}

std::vector<SimTime> splitNumbers(const std::string& s) {
    std::vector<SimTime> out;
    std::stringstream ss(s);
    std::string item;
    while (std::getline(ss, item, ',')) out.push_back(std::stoll(item));
    return out;
}

std::string scriptToString(const std::vector<ResourceAction>& script) {
    if (script.empty()) return "-";
    std::string s;
    for (const auto& a : script) {
        s += (s.empty() ? "" : ",") + std::string(a.kind == ResourceAction::Kind::Acquire ? "acq" : "rel") + ":" +
             std::to_string(a.resource) + "@" + std::to_string(a.atCpu) + "x" + std::to_string(a.count);
    }
    return s;
}

std::vector<ResourceAction> parseScript(const std::string& s) {
    std::vector<ResourceAction> out;
    if (s == "-") return out;
    std::stringstream ss(s);
    std::string item;
    while (std::getline(ss, item, ',')) {
        ResourceAction a{};
        char kind[4] = {};
        long long r = 0, at = 0, n = 0;
        if (std::sscanf(item.c_str(), "%3[a-z]:%lld@%lldx%lld", kind, &r, &at, &n) != 4) {
            throw std::runtime_error("corrupt resource step '" + item + "' in session file");
        }
        a.kind = std::string(kind) == "acq" ? ResourceAction::Kind::Acquire : ResourceAction::Kind::Release;
        a.resource = static_cast<ResourceId>(r);
        a.atCpu = at;
        a.count = static_cast<std::int32_t>(n);
        out.push_back(a);
    }
    return out;
}

}  // namespace

Session Session::load(const std::filesystem::path& file) {
    Session s;
    std::ifstream in(file);
    if (!in) return s;
    std::string line;
    int lineNo = 0;
    while (std::getline(in, line)) {
        ++lineNo;
        if (line.empty() || line[0] == '#') continue;
        std::istringstream ls(line);
        std::string kind;
        ls >> kind;
        try {
            if (kind == "setting") {
                std::string key, value;
                ls >> key >> value;
                if (key == "cores") s.cores = std::stoi(value);
                else if (key == "switch-cost") s.switchCost = std::stoll(value);
                else if (key == "initial-switch") s.chargeInitialDispatch = value == "1";
                else if (key == "algorithm") s.algorithm = value;
                else if (key == "per-core") s.perCore = value == "1";
                else if (key == "steal") s.steal = value == "1";
                else if (key == "balance") s.balance = std::stoll(value);
                else if (key == "memory") s.memory = std::stoll(value);
                else if (key == "deadlock") s.deadlock = parseDeadlockHandling(value);
                else if (key == "inheritance") s.inheritance = value == "1";
                else if (key == "starvation") s.starvation = std::stoll(value);
            } else if (kind == "resource") {
                std::string name;
                std::int32_t n = 0;
                ls >> name >> n;
                s.resources.emplace_back(name, n);
            } else if (kind == "process") {
                std::string name, category, affinity, bursts, script;
                SimTime arrival = 0;
                Priority prio = 0;
                MemoryKb mem = 0;
                ls >> name >> arrival >> prio >> category >> mem >> affinity >> bursts >> script;
                ProcessSpec p{name, arrival, prio, BurstSequence::alternating(splitNumbers(bursts)), mem,
                              std::nullopt, category};
                p.affinityMask = std::stoull(affinity, nullptr, 16);
                p.resources = parseScript(script);
                s.processes.push_back(std::move(p));
            }
        } catch (const std::exception& e) {
            throw std::runtime_error(file.string() + ":" + std::to_string(lineNo) + ": " + e.what());
        }
    }
    return s;
}

void Session::save(const std::filesystem::path& file) const {
    std::ofstream out(file);
    if (!out) throw std::runtime_error("cannot write session file " + file.string());
    out << "# process-scheduler session v1 (edit with the scheduler CLI)\n"
        << "setting cores " << cores << "\nsetting switch-cost " << switchCost << "\nsetting initial-switch "
        << (chargeInitialDispatch ? 1 : 0) << "\nsetting algorithm " << algorithm << "\nsetting per-core "
        << (perCore ? 1 : 0) << "\nsetting steal " << (steal ? 1 : 0) << "\nsetting balance " << balance
        << "\nsetting memory " << memory << "\nsetting deadlock " << toString(deadlock) << "\nsetting inheritance "
        << (inheritance ? 1 : 0) << "\nsetting starvation " << starvation << '\n';
    for (const auto& [name, n] : resources) out << "resource " << name << ' ' << n << '\n';
    for (const auto& p : processes) {
        out << "process " << p.name << ' ' << p.arrivalTime << ' ' << p.priority << ' ' << p.category << ' '
            << p.memoryKb << ' ' << std::hex << p.affinityMask << std::dec << ' ' << joinBursts(p.bursts) << ' '
            << scriptToString(p.resources) << '\n';
    }
}

EngineConfig Session::engineConfig() const {
    EngineConfig c;
    c.cores = cores;
    c.contextSwitchCost = switchCost;
    c.chargeInitialDispatch = chargeInitialDispatch;
    c.memoryCapacity = memory;
    c.resourceTypes = resources;
    c.deadlockHandling = deadlock;
    c.priorityInheritance = inheritance;
    c.starvationThreshold = starvation;
    return c;
}

std::string Session::effectivePolicy() const {
    if (!perCore) return algorithm;
    std::string spec = "percore:" + std::to_string(cores) + ":" + algorithm;
    if (steal) spec += ":steal";
    if (balance > 0) spec += ":balance=" + std::to_string(balance);
    return spec;
}

ResourceId Session::resourceId(const std::string& name) const {
    for (std::size_t i = 0; i < resources.size(); ++i) {
        if (resources[i].first == name) return static_cast<ResourceId>(i);
    }
    throw std::invalid_argument("unknown resource '" + name + "' (add it with: scheduler resource --name " + name +
                                " --instances 1)");
}

}  // namespace sched::cli
