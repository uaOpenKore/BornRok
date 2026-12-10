#pragma once
#include <algorithm>
#include <cctype>
#include <string>
#include <unordered_map>
#include <vector>

#include "core/Types.hpp"

namespace uaro {

// The classic client's data/resnametable.txt: lines `<name>#<real name>#`. For maps it lets a server map
// with no files of its own use another map's files (airplane_01 -> airplane, y_airport -> airport,
// lhz_airport, PvP and guild rooms, bossnia_01-04 ... ~200 maps; uaRO-HD 3.0.24-beta.140 reads the same
// table). Returns map base -> clone base (lowercased), from the `.rsw` lines only; identity lines are dropped.
inline std::unordered_map<std::string, std::string> parseResNameMaps(const std::vector<u8>& bytes) {
    std::unordered_map<std::string, std::string> out;
    auto lower = [](std::string s) {
        std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return s;
    };
    auto rswBase = [&](const std::string& f) -> std::string {
        const std::string l = lower(f);
        if (l.size() <= 4 || l.compare(l.size() - 4, 4, ".rsw") != 0) return {};
        if (l.find_first_of("\\/") != std::string::npos) return {};  // map files live directly in data/
        return l.substr(0, l.size() - 4);
    };
    const std::string s(bytes.begin(), bytes.end());
    usize pos = 0;
    while (pos < s.size()) {
        const usize nl = s.find('\n', pos);
        usize beg = pos, end = (nl == std::string::npos) ? s.size() : nl;
        pos = (nl == std::string::npos) ? s.size() : nl + 1;
        while (end > beg && (s[end - 1] == '\r' || s[end - 1] == ' ')) --end;
        const std::string line = s.substr(beg, end - beg);
        if (line.size() < 3 || (line[0] == '/' && line[1] == '/')) continue;
        const usize h1 = line.find('#');
        if (h1 == std::string::npos) continue;
        const usize h2 = line.find('#', h1 + 1);
        const std::string from = rswBase(line.substr(0, h1));
        const std::string to = rswBase(line.substr(h1 + 1, h2 == std::string::npos ? std::string::npos : h2 - h1 - 1));
        if (!from.empty() && !to.empty() && from != to) out[from] = to;
    }
    return out;
}

// Which map's files to load for server map `base`: its own when the content has them (a real
// lhz_airport.rsw beats the table), else the table's clone, else the name as is.
inline std::string resolveMapFileBase(const std::unordered_map<std::string, std::string>& table,
                                      const std::string& base, bool ownRswExists) {
    if (ownRswExists) return base;
    std::string l = base;
    std::transform(l.begin(), l.end(), l.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    const auto it = table.find(l);
    return it != table.end() ? it->second : base;
}

}  // namespace uaro
