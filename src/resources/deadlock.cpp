#include "resources/deadlock.hpp"

#include <algorithm>
#include <functional>
#include <set>
#include <sstream>

namespace sched {

SafetyResult bankersSafety(const ResourceVector& available, const std::map<Pid, ResourceVector>& maximum,
                           const std::map<Pid, ResourceVector>& allocation) {
    SafetyResult res;
    ResourceVector work = available;
    std::map<Pid, ResourceVector> need;
    for (const auto& [pid, max] : maximum) {
        ResourceVector n = max;
        if (const auto a = allocation.find(pid); a != allocation.end()) {
            for (std::size_t i = 0; i < n.size(); ++i) n[i] -= a->second[i];
        }
        need[pid] = n;
    }
    std::set<Pid> unfinished;
    for (const auto& [pid, n] : need) unfinished.insert(pid);
    for (bool progress = true; progress && !unfinished.empty();) {
        progress = false;
        for (Pid pid : unfinished) {  // ascending: lowest eligible PID first
            if (!lessOrEqual(need[pid], work)) continue;
            if (const auto a = allocation.find(pid); a != allocation.end()) {
                for (std::size_t i = 0; i < work.size(); ++i) work[i] += a->second[i];
            }
            res.sequence.push_back(pid);
            unfinished.erase(pid);
            progress = true;
            break;
        }
    }
    res.safe = unfinished.empty();
    res.stuck.assign(unfinished.begin(), unfinished.end());
    return res;
}

bool bankersRequestIsSafe(const ResourceState& state, Pid pid, const ResourceVector& request) {
    ResourceVector avail = state.available;
    auto alloc = state.allocation;
    auto& a = alloc.try_emplace(pid, ResourceVector(avail.size(), 0)).first->second;
    for (std::size_t i = 0; i < avail.size(); ++i) {
        if (request[i] > avail[i]) return false;
        avail[i] -= request[i];
        a[i] += request[i];
    }
    return bankersSafety(avail, state.maximum, alloc).safe;
}

DetectionResult detectDeadlock(const ResourceState& state) {
    DetectionResult res;
    ResourceVector work = state.available;
    std::set<Pid> all;
    for (const auto& [pid, a] : state.allocation) all.insert(pid);
    for (const auto& [pid, r] : state.request) all.insert(pid);
    std::set<Pid> unfinished;
    for (Pid pid : all) {
        // A process holding nothing cannot be part of a deadlock cycle.
        if (state.allocation.contains(pid)) unfinished.insert(pid);
    }
    auto requestOf = [&](Pid pid) {
        const auto it = state.request.find(pid);
        return it == state.request.end() ? ResourceVector(work.size(), 0) : it->second;
    };
    for (bool progress = true; progress;) {
        progress = false;
        for (Pid pid : unfinished) {
            if (!lessOrEqual(requestOf(pid), work)) continue;
            const auto& a = state.allocation.at(pid);
            for (std::size_t i = 0; i < work.size(); ++i) work[i] += a[i];
            unfinished.erase(pid);
            progress = true;
            break;
        }
    }
    res.deadlocked = !unfinished.empty();
    res.processes.assign(unfinished.begin(), unfinished.end());
    if (res.deadlocked) {
        // Cycles among the deadlocked processes only.
        auto wfg = waitForGraph(state);
        std::map<Pid, std::vector<Pid>> sub;
        for (Pid p : res.processes) {
            for (Pid q : wfg[p]) {
                if (unfinished.contains(q)) sub[p].push_back(q);
            }
        }
        res.cycles = findCycles(sub);
    }
    return res;
}

std::map<Pid, std::vector<Pid>> waitForGraph(const ResourceState& state) {
    std::map<Pid, std::vector<Pid>> g;
    for (const auto& [p, req] : state.request) {
        auto& out = g[p];
        for (const auto& [q, alloc] : state.allocation) {
            if (q == p) continue;
            for (std::size_t i = 0; i < req.size(); ++i) {
                if (req[i] > 0 && alloc[i] > 0) {
                    out.push_back(q);
                    break;
                }
            }
        }
    }
    return g;
}

std::vector<std::vector<Pid>> findCycles(const std::map<Pid, std::vector<Pid>>& graph) {
    // Tarjan's SCC, then one simple cycle per non-trivial component via DFS.
    std::map<Pid, int> index, low;
    std::set<Pid> onStack;
    std::vector<Pid> stack;
    std::vector<std::vector<Pid>> sccs;
    int counter = 0;
    std::set<Pid> nodes;
    for (const auto& [p, out] : graph) {
        nodes.insert(p);
        nodes.insert(out.begin(), out.end());
    }
    auto edges = [&](Pid p) -> const std::vector<Pid>& {
        static const std::vector<Pid> none;
        const auto it = graph.find(p);
        return it == graph.end() ? none : it->second;
    };
    std::function<void(Pid)> strong = [&](Pid v) {
        index[v] = low[v] = counter++;
        stack.push_back(v);
        onStack.insert(v);
        for (Pid w : edges(v)) {
            if (!index.contains(w)) {
                strong(w);
                low[v] = std::min(low[v], low[w]);
            } else if (onStack.contains(w)) {
                low[v] = std::min(low[v], index[w]);
            }
        }
        if (low[v] == index[v]) {
            std::vector<Pid> comp;
            Pid w;
            do {
                w = stack.back();
                stack.pop_back();
                onStack.erase(w);
                comp.push_back(w);
            } while (w != v);
            sccs.push_back(comp);
        }
    };
    for (Pid p : nodes) {
        if (!index.contains(p)) strong(p);
    }
    std::vector<std::vector<Pid>> cycles;
    for (auto& comp : sccs) {
        const std::set<Pid> in(comp.begin(), comp.end());
        const Pid start = *in.begin();
        const auto& self = edges(start);
        if (comp.size() == 1 && std::find(self.begin(), self.end(), start) == self.end()) continue;
        // DFS inside the component from its smallest PID back to itself.
        std::vector<Pid> path{start};
        std::set<Pid> visited{start};
        std::function<bool(Pid)> dfs = [&](Pid v) {
            for (Pid w : edges(v)) {
                if (!in.contains(w)) continue;
                if (w == start) return true;
                if (visited.insert(w).second) {
                    path.push_back(w);
                    if (dfs(w)) return true;
                    path.pop_back();
                }
            }
            return false;
        };
        if (dfs(start)) cycles.push_back(path);
    }
    std::sort(cycles.begin(), cycles.end());
    return cycles;
}

std::string renderResourceState(const ResourceState& s) {
    std::ostringstream os;
    auto vec = [&](const ResourceVector& v) {
        std::string out;
        for (std::size_t i = 0; i < v.size(); ++i) out += (i ? " " : "") + std::to_string(v[i]);
        return out;
    };
    os << "Resources:";
    for (std::size_t i = 0; i < s.names.size(); ++i) os << ' ' << s.names[i] << '(' << s.total[i] << ')';
    os << "\nAvailable:  " << vec(s.available) << '\n';
    std::set<Pid> pids;
    for (const auto& [p, v] : s.allocation) pids.insert(p);
    for (const auto& [p, v] : s.request) pids.insert(p);
    for (const auto& [p, v] : s.maximum) pids.insert(p);
    os << "PID   Allocated   Requested   Max\n";
    const ResourceVector zero(s.total.size(), 0);
    for (Pid p : pids) {
        auto get = [&](const std::map<Pid, ResourceVector>& m) {
            const auto it = m.find(p);
            return it == m.end() ? zero : it->second;
        };
        os << 'P' << p << std::string(p < 10 ? 4 : 3, ' ') << vec(get(s.allocation)) << "       "
           << vec(get(s.request)) << "       " << (s.maximum.contains(p) ? vec(s.maximum.at(p)) : "-") << '\n';
    }
    const auto wfg = waitForGraph(s);
    os << "Wait-for edges:";
    bool any = false;
    for (const auto& [p, out] : wfg) {
        for (Pid q : out) {
            os << " P" << p << "->P" << q;
            any = true;
        }
    }
    os << (any ? "\n" : " none\n");
    return os.str();
}

std::string resourceGraphDot(const ResourceState& s) {
    std::ostringstream os;
    os << "digraph RAG {\n  rankdir=LR;\n  node [fontname=Helvetica];\n";
    for (std::size_t i = 0; i < s.names.size(); ++i) {
        os << "  R" << i << " [shape=box, label=\"" << s.names[i] << " (" << s.total[i] << ")\"];\n";
    }
    std::set<Pid> pids;
    for (const auto& [p, v] : s.allocation) pids.insert(p);
    for (const auto& [p, v] : s.request) pids.insert(p);
    for (Pid p : pids) os << "  P" << p << " [shape=circle];\n";
    for (const auto& [p, v] : s.allocation) {
        for (std::size_t i = 0; i < v.size(); ++i) {
            if (v[i] > 0) os << "  R" << i << " -> P" << p << " [label=\"" << v[i] << "\"];\n";
        }
    }
    for (const auto& [p, v] : s.request) {
        for (std::size_t i = 0; i < v.size(); ++i) {
            if (v[i] > 0) os << "  P" << p << " -> R" << i << " [style=dashed, label=\"" << v[i] << "\"];\n";
        }
    }
    os << "}\n";
    return os.str();
}

}  // namespace sched
