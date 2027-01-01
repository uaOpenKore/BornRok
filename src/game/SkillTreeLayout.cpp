#include "game/SkillTreeLayout.hpp"

#include "resource/GrfData.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <unordered_map>
#include <unordered_set>

namespace uaro {

SkillTreeLayout skillTreeLayout(u16 job, const GrfData& grf, const std::vector<net::SkillInfo>& open) {
    SkillTreeLayout out;
    std::size_t n = 0;
    const skilltree::Row* rows = skilltree::rows(n);
    auto rank = [](u16 j) {
        if (j == 0 || j == 4001 || j == 4023) return 0;
        if ((j >= 1 && j <= 6) || j == 24 || j == 25 || j == 4046 || (j >= 4002 && j <= 4007) ||
            (j >= 4024 && j <= 4029))
            return 1;
        if (j >= 4008 && j <= 4022) return 3;
        return 2;
    };
    std::unordered_map<u16, int> tier;
    for (std::size_t i = 0; i < n; ++i) {
        const int r = rank(rows[i].job);
        auto it = tier.find(rows[i].id);
        if (it == tier.end() || r < it->second) tier[rows[i].id] = r;
    }
    std::vector<SkillTreeCell> sec[5];
    std::unordered_set<u16> inTree;
    for (std::size_t i = 0; i < n; ++i) {
        if (rows[i].job != job || !inTree.insert(rows[i].id).second) continue;
        SkillTreeCell c;
        c.id = rows[i].id;
        c.maxLv = rows[i].maxLv;
        c.name = rows[i].name;
        if (c.name.empty()) c.name = grf.skillInternal(c.id);
        std::copy(std::begin(rows[i].need), std::end(rows[i].need), c.need);
        sec[std::clamp(tier[c.id], 0, 3)].push_back(std::move(c));
    }
    for (const auto& s : open)  // open skills outside the tree (quest / item skills): their own group
        if (s.id != 0 && !inTree.count(s.id)) {
            SkillTreeCell c;
            c.id = s.id;
            c.maxLv = static_cast<u8>(std::min<int>(255, std::max<int>(1, s.level)));
            c.name = s.name;
            sec[4].push_back(std::move(c));
        }
    const auto& lubs = grf.skillTreeCells();
    for (auto& v : sec) {
        if (v.empty()) continue;
        // The lub job whose grid holds most of this group (the player's own job wins a tie).
        const std::unordered_map<u16, u16>* grid = nullptr;
        int best = 0;
        for (const auto& [lj, m] : lubs) {
            int hits = 0;
            for (const auto& c : v) hits += m.count(c.id) ? 1 : 0;
            if (hits > best || (hits == best && hits > 0 && lj == job)) { best = hits; grid = &m; }
        }
        std::unordered_set<int> used;
        std::vector<SkillTreeCell*> loose;
        for (auto& c : v) {
            auto it = grid ? grid->find(c.id) : decltype(grid->end()){};
            if (grid && it != grid->end() && !used.count(it->second)) {
                used.insert(it->second);
                c.row = it->second / 7;
                c.col = it->second % 7;
            } else {
                loose.push_back(&c);
            }
        }
        int nextFree = 0;
        for (SkillTreeCell* c : loose) {
            while (used.count(nextFree)) ++nextFree;
            used.insert(nextFree);
            c->row = nextFree / 7;
            c->col = nextFree % 7;
        }
        // Logical layout per tier (S. 20.12 «нужно логическое размещение»): a skill's row is how deep it sits in
        // its tier's chain (no need inside the tier = the first row, then one row below its deepest need there);
        // within a row the skills stand under the middle of what they need, the ones that lead somewhere first,
        // the lone ones (First Aid, quest skills) at the end. The lub grid only gives the order to start from.
        {
            std::unordered_map<u16, SkillTreeCell*> here;
            for (auto& c : v) here[c.id] = &c;
            std::unordered_map<u16, int> depth;
            std::function<int(const SkillTreeCell&, int)> depthOf = [&](const SkillTreeCell& c, int guard) -> int {
                if (auto it = depth.find(c.id); it != depth.end()) return it->second;
                int d = 0;
                if (guard < 16)
                    for (const auto& nd : c.need)
                        if (auto it = here.find(nd.id); nd.id != 0 && it != here.end() && it->second != &c)
                            d = std::max(d, depthOf(*it->second, guard + 1) + 1);
                depth[c.id] = d;
                return d;
            };
            std::unordered_map<u16, int> kids;  // how many skills of the tier need this one
            int layers = 0;
            for (auto& c : v) {
                layers = std::max(layers, depthOf(c, 0) + 1);
                for (const auto& nd : c.need)
                    if (nd.id != 0 && here.count(nd.id) && nd.id != c.id) ++kids[nd.id];
            }
            std::vector<std::vector<SkillTreeCell*>> layer(static_cast<std::size_t>(layers));
            for (auto& c : v) layer[static_cast<std::size_t>(depth[c.id])].push_back(&c);
            const auto lubOrder = [](const SkillTreeCell* a, const SkillTreeCell* b) { return a->row * 7 + a->col < b->row * 7 + b->col; };
            std::unordered_map<u16, float> xOf;
            int row = 0;
            for (int li = 0; li < layers; ++li) {
                auto& lay = layer[static_cast<std::size_t>(li)];
                std::vector<std::pair<float, SkillTreeCell*>> want;  // wished column
                if (li == 0) {
                    std::stable_sort(lay.begin(), lay.end(), lubOrder);
                    std::stable_partition(lay.begin(), lay.end(), [&](const SkillTreeCell* c) { return kids[c->id] > 0; });
                    for (std::size_t k = 0; k < lay.size(); ++k)
                        want.push_back({static_cast<float>(k % kTreeCols), lay[k]});
                } else {
                    std::stable_sort(lay.begin(), lay.end(), lubOrder);
                    for (SkillTreeCell* c : lay) {
                        float sx = 0.0f;
                        int nx = 0;
                        for (const auto& nd : c->need)
                            if (auto it = xOf.find(nd.id); nd.id != 0 && here.count(nd.id) && it != xOf.end())
                                sx += it->second, ++nx;
                        want.push_back({nx ? sx / static_cast<float>(nx) : 0.0f, c});
                    }
                    std::stable_sort(want.begin(), want.end(),
                                     [](const auto& a, const auto& b) { return a.first < b.first; });
                }
                // place the row(s): at most kTreeCols a row, each as near its wished column as the order allows
                for (std::size_t from = 0; from < want.size(); from += kTreeCols) {
                    const std::size_t cnt = std::min<std::size_t>(kTreeCols, want.size() - from);
                    std::vector<int> col(cnt);
                    int prev = -1;
                    for (std::size_t k = 0; k < cnt; ++k) {
                        col[k] = std::max(prev + 1, static_cast<int>(std::lround(want[from + k].first)));
                        prev = col[k];
                    }
                    for (std::size_t k = cnt; k-- > 0;) {  // pushed past the right edge: back left
                        const int maxCol = kTreeCols - static_cast<int>(cnt - k);
                        if (col[k] > maxCol) col[k] = maxCol;
                        if (k + 1 < cnt && col[k] >= col[k + 1]) col[k] = col[k + 1] - 1;
                    }
                    for (std::size_t k = 0; k < cnt; ++k) {
                        SkillTreeCell* c = want[from + k].second;
                        c->row = row;
                        c->col = col[k];
                        xOf[c->id] = static_cast<float>(col[k]);
                    }
                    ++row;
                }
            }
        }
        int minRow = 1 << 20, maxRow = 0;
        for (const auto& c : v) { minRow = std::min(minRow, c.row); maxRow = std::max(maxRow, c.row); }
        out.secStart.push_back(out.rows);
        for (auto& c : v) { c.row = c.row - minRow + out.rows; out.cells.push_back(std::move(c)); }
        out.rows += maxRow - minRow + 1;
    }
    for (const SkillTreeCell& c : out.cells) out.cols = std::max(out.cols, c.col + 1);
    return out;
}

}  // namespace uaro
