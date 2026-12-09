#pragma once

#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace sched::cli {

/// Minimal command-line parser: `command --key value --flag ...`.
/// Options may repeat (`--lock A --lock B`). Values never start with "--".
class Args {
public:
    Args(int argc, char** argv, int first) {
        for (int i = first; i < argc; ++i) {
            std::string a = argv[i];
            if (a.rfind("--", 0) != 0) throw std::invalid_argument("unexpected argument '" + a + "'");
            a = a.substr(2);
            if (const auto eq = a.find('='); eq != std::string::npos) {
                values_[a.substr(0, eq)].push_back(a.substr(eq + 1));
            } else if (i + 1 < argc && std::string(argv[i + 1]).rfind("--", 0) != 0) {
                values_[a].push_back(argv[++i]);
            } else {
                values_[a].push_back("");  // flag
            }
        }
    }

    [[nodiscard]] bool has(const std::string& k) const { return values_.contains(k); }

    [[nodiscard]] std::optional<std::string> get(const std::string& k) {
        used_.insert(k);
        const auto it = values_.find(k);
        if (it == values_.end()) return std::nullopt;
        if (it->second.back().empty()) throw std::invalid_argument("--" + k + " needs a value");
        return it->second.back();
    }
    [[nodiscard]] std::string get(const std::string& k, const std::string& def) { return get(k).value_or(def); }
    [[nodiscard]] long long num(const std::string& k, long long def) {
        const auto v = get(k);
        if (!v) return def;
        try {
            std::size_t pos = 0;
            const long long n = std::stoll(*v, &pos);
            if (pos != v->size()) throw std::invalid_argument("");
            return n;
        } catch (const std::exception&) {
            throw std::invalid_argument("--" + k + " expects a number, got '" + *v + "'");
        }
    }
    [[nodiscard]] bool flag(const std::string& k) {
        used_.insert(k);
        const auto it = values_.find(k);
        if (it == values_.end()) return false;
        const std::string& v = it->second.back();
        if (v.empty() || v == "on" || v == "true" || v == "yes" || v == "1") return true;
        if (v == "off" || v == "false" || v == "no" || v == "0") return false;
        throw std::invalid_argument("--" + k + " expects on/off");
    }
    [[nodiscard]] std::vector<std::string> all(const std::string& k) {
        used_.insert(k);
        const auto it = values_.find(k);
        return it == values_.end() ? std::vector<std::string>{} : it->second;
    }
    /// Throws on options the command did not read (catches typos).
    void rejectUnknown() const {
        for (const auto& [k, v] : values_) {
            if (!used_.contains(k)) throw std::invalid_argument("unknown option --" + k);
        }
    }

private:
    std::map<std::string, std::vector<std::string>> values_;
    std::set<std::string> used_;
};

}  // namespace sched::cli
