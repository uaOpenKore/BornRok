// Refining, forging, brewing: see CraftCalc.hpp.
#include "resource/CraftCalc.hpp"

#include "resource/CalcSkillIds.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace uaro::calc {

int refineStep(const RefineWay& w, int refine) {
    const int wlv = std::clamp(w.weaponLv, 0, 4);
    const int n = refine + 1;
    if (refine < 0 || n > 20) return 0;
    const int safe = refineBonus()[wlv].safe;
    if (n <= safe) return 10000;
    // the original fall from the first unsafe step to the one of +10, spread to +20
    const int first = refineChance(wlv, safe) * 100, last = refineChance(wlv, 9) * 100;
    int c = first - (first - last) * (n - (safe + 1)) / (20 - (safe + 1));
    c += w.dex * 100 / 13 + w.luk * 100 / 14;
    c = std::min(c, 10000);
    if (w.bySkill && c < 10000) c += std::max(0, w.jobLevel - 50) * 50;
    return std::min(c, 10000);
}

RefineCost refineCost(const RefineWay& w, int from, int to) {
    RefineCost r;
    from = std::clamp(from, 0, 19), to = std::clamp(to, from + 1, 20);
    const bool weapon = w.weaponLv > 0;
    const bool hd = w.protection && !w.bySkill;
    static constexpr u32 kSkillOre[5] = {0, 1010, 1011, 984, 984};
    static constexpr int kFee[5] = {2000, 50, 200, 5000, 20000};
    r.oreId = w.bySkill ? kSkillOre[std::clamp(w.weaponLv, 0, 4)] : weapon ? 984 : 985;
    r.extraId = weapon ? 6224 : 6223;
    r.hdOreId = weapon ? 6240 : 6241, r.hdExtraId = weapon ? 6226 : 6225;
    // x[n] = cost[n] + p x[n+1] + the failures' part, for each of the seven sums at once; n = 0 .. to-1
    enum { Items, Tries, Ore, Extra, HdOre, HdExtra, Zeny, Sums };
    std::vector<std::array<double, 20>> a(static_cast<usize>(to));
    std::vector<std::array<double, Sums>> x(static_cast<usize>(to));
    for (int n = 0; n < to; ++n) {
        auto& row = a[static_cast<usize>(n)];
        auto& c = x[static_cast<usize>(n)];
        row.fill(0), c.fill(0);
        const double p = refineStep(w, n) / 10000.0;
        row[static_cast<usize>(n)] += 1;
        if (n + 1 < to) row[static_cast<usize>(n + 1)] -= p;
        const auto back = [&](int level, double q) { row[static_cast<usize>(std::max(0, level))] -= q; };
        const bool useHd = hd && p < 1;  // no need of it on the safe steps
        const double lost = 1 - p, one = w.bySkill ? 0.0 : 0.01;  // the NPC: 1% of the failures take one level only
        back(n - 1, lost * one);
        if (useHd) back(n - 3, lost * (1 - one));
        else {
            back(0, lost * (1 - one));
            c[Items] = lost * (1 - one);
        }
        c[Tries] = 1;
        c[useHd ? HdOre : Ore] = 1;
        if (useHd) c[HdExtra] = 1;
        else if (n >= 10) c[Extra] = 1;
        c[Zeny] = w.bySkill ? 0 : kFee[std::clamp(w.weaponLv, 0, 4)];
    }
    for (int i = 0; i < to; ++i) {  // Gauss
        int best = i;
        for (int k = i + 1; k < to; ++k)
            if (std::fabs(a[static_cast<usize>(k)][static_cast<usize>(i)]) > std::fabs(a[static_cast<usize>(best)][static_cast<usize>(i)])) best = k;
        std::swap(a[static_cast<usize>(i)], a[static_cast<usize>(best)]), std::swap(x[static_cast<usize>(i)], x[static_cast<usize>(best)]);
        const double d = a[static_cast<usize>(i)][static_cast<usize>(i)];
        if (d == 0) return r;
        for (int k = 0; k < to; ++k) {
            if (k == i) continue;
            const double f = a[static_cast<usize>(k)][static_cast<usize>(i)] / d;
            if (f == 0) continue;
            for (int j = i; j < to; ++j) a[static_cast<usize>(k)][static_cast<usize>(j)] -= f * a[static_cast<usize>(i)][static_cast<usize>(j)];
            for (usize j = 0; j < Sums; ++j) x[static_cast<usize>(k)][j] -= f * x[static_cast<usize>(i)][j];
        }
    }
    const auto& s = x[static_cast<usize>(from)];
    const double d = a[static_cast<usize>(from)][static_cast<usize>(from)];
    r.items = 1 + s[Items] / d, r.tries = s[Tries] / d, r.ore = s[Ore] / d, r.extra = s[Extra] / d;
    r.hdOre = s[HdOre] / d, r.hdExtra = s[HdExtra] / d, r.zeny = s[Zeny] / d;
    r.straight = 100;
    for (int n = from; n < to; ++n) r.straight *= refineStep(w, n) / 10000.0;
    return r;
}

std::vector<const RecipeRow*> recipes(CraftKind kind) {
    std::vector<const RecipeRow*> out;
    std::size_t n = 0;
    const RecipeRow* const t = recipeRows(n);
    for (std::size_t i = 0; i < n; ++i) {
        const CraftKind k = t[i].kind <= 3 ? CraftKind::Forge : t[i].kind <= 20 ? CraftKind::Cook : CraftKind::Brew;
        if (k == kind) out.push_back(&t[i]);
    }
    return out;
}
std::vector<const RecipeRow*> recipes(CraftKind kind, int job) {
    std::vector<const RecipeRow*> out = recipes(kind);
    std::erase_if(out, [&](const RecipeRow* r) { return r->skill && !hasSkill(job, r->skill); });
    return out;
}
std::vector<Material> materials(const RecipeRow& r) {
    std::vector<Material> out;
    for (const char* p = r.mats; *p;) {
        char* e = nullptr;
        Material m{static_cast<u32>(std::strtoul(p, &e, 10)), 0};
        if (*e == ':') m.amount = static_cast<int>(std::strtol(e + 1, &e, 10));
        out.push_back(m);
        p = *e == ',' ? e + 1 : e;
        if (*e && *e != ',') break;
    }
    return out;
}
std::vector<u16> craftSkills(const RecipeRow& r) {
    const auto list = [](std::initializer_list<int> v) { return std::vector<u16>(v.begin(), v.end()); };
    if (r.kind <= 3) return r.kind >= 3 ? list({r.skill, sk::BS_WEAPONRESEARCH, sk::BS_ORIDEOCON}) : list({r.skill, sk::BS_WEAPONRESEARCH});
    switch (r.skill) {
        case sk::BS_IRON: case sk::BS_STEEL: return list({r.skill});
        case sk::BS_ENCHANTEDSTONE: return r.item == 1000 ? list({}) : list({r.skill});
        case sk::AM_PHARMACY: return list({sk::AM_PHARMACY, sk::AM_LEARNINGPOTION});
        case sk::SA_CREATECON:
            return list({sk::SA_ADVANCEDBOOK, r.item == 12114 ? sk::SA_FLAMELAUNCHER : r.item == 12115 ? sk::SA_FROSTWEAPON : r.item == 12116 ? sk::SA_SEISMICWEAPON : sk::SA_LIGHTNINGLOADER});
        default: return {};
    }
}

int craftChance(const RecipeRow& r, const CraftWay& w) {
    const auto lv = [&](int id) {
        const auto it = w.skills.find(static_cast<u16>(id));
        return it == w.skills.end() ? 0 : it->second;
    };
    int c = 5000;
    if (r.kind <= 3) {
        static constexpr int kAnvil[4] = {0, 300, 500, 1000};
        c = 5000 + w.jobLevel * 20 + w.dex * 10 + w.luk * 10 + lv(r.skill) * 500 + lv(sk::BS_WEAPONRESEARCH) * 100;
        if (r.kind >= 3) c += lv(sk::BS_ORIDEOCON) * 100;
        c -= (w.element ? 2000 : 0) + w.stars * 1500 + (r.kind > 1 ? r.kind * 1000 : 0);
        c += kAnvil[std::clamp(w.anvil, 0, 3)];
    } else if (r.kind <= 20) {
        c = w.kit >= 5 ? 10000 : 1200 * w.kit + 7000 - 700 * (r.kind - 10);
    } else {
        switch (r.skill) {
            case sk::BS_IRON: case sk::BS_STEEL: case sk::BS_ENCHANTEDSTONE:
                c = w.jobLevel * 20 + w.dex * 10 + w.luk * 10 + lv(r.skill) * 500 + (r.item == 998 ? 4000 : r.item == 999 ? 3000 : 1000);
                if (r.item == 1000) c = 100000;
                break;
            case sk::ASC_CDP: c = 2000 + 40 * w.dex + 20 * w.luk; break;
            case sk::AL_HOLYWATER: c = 100000; break;
            case sk::AM_PHARMACY:
                c = lv(sk::AM_LEARNINGPOTION) * 100 + lv(sk::AM_PHARMACY) * 300 + w.jobLevel * 20 + w.int_ * 5 + w.dex * 10 + w.luk * 10;
                switch (r.item) {
                    case 501: case 503: case 504: case 605: case 606: c += 2000; break;
                    case 505: c -= 500; break;
                    case 545: case 546: case 547: case 7139: c -= 1000; break;
                    case 970: c += 1000; break;
                    default: break;
                }
                break;
            case sk::SA_CREATECON: {
                c = lv(sk::SA_ADVANCEDBOOK) * 100 + w.jobLevel * 20 + w.int_ * 10 + w.dex * 10;
                const int e = craftSkills(r)[1];
                if (lv(e) > 0) c += 1000 * lv(e) - 500;
                break;
            }
            default: break;
        }
    }
    if (w.baby) c = c * 80 / 100;
    return std::clamp(c, 1, 10000);
}

}  // namespace uaro::calc
