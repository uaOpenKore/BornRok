#include "resource/GrfData.hpp"

#include <cstdlib>

#include "resource/LuaTables.hpp"

extern "C" {
#include "lua.h"
}

namespace uaro {

namespace {
constexpr const char* kBase = "data/luafiles514/lua files/";
}

bool GrfData::load(const Reader& read) {
    loaded_ = false;
    jobSprite_.clear();
    npcSprite_.clear();

    LuaTables lt;
    auto runLub = [&](const std::string& rel, const char* chunk) -> bool {
        auto bytes = read(std::string(kBase) + rel);
        if (!bytes || bytes->empty()) return false;
        return lt.run(bytes->data(), bytes->size(), chunk);
    };

    // Enum bootstrap: npcidentity.lub builds `jobtbl` (JT_NOVICE->id, ...); promote it to bare globals
    // so the data lubs below resolve `JT_*` exactly like the original client does.
    const bool haveEnum = runLub("datainfo/npcidentity.lub", "npcidentity");
    if (haveEnum) lt.promoteToGlobals("jobtbl");

    // NPC / monster / pet sprite folder names: JobNameTable[classId] = folder.
    if (runLub("datainfo/jobname.lub", "jobname")) {
        std::vector<std::pair<i64, std::string>> m;
        if (lt.stringMap("JobNameTable", m))
            for (auto& e : m)
                if (e.first >= 0) npcSprite_[static_cast<u32>(e.first)] = std::move(e.second);
    }

    // Player body sprite folder names (gendered file): pcJobTbl2[jobId] = folder.
    if (runLub("datainfo/pcjobnamegender_f.lub", "pcjobname")) {
        std::vector<std::pair<i64, std::string>> m;
        if (lt.stringMap("pcJobTbl2", m))
            for (auto& e : m)
                if (e.first >= 0) jobSprite_[static_cast<u32>(e.first)] = std::move(e.second);
    }

    // Status-effect tooltip text: efstids.lub defines the EFST_* ids that stateiconinfo.lub keys its
    // StateIconList by; running efstids first lets the numeric keys resolve like the original client.
    runLub("stateicon/efstids.lub", "efstids");
    if (runLub("stateicon/stateiconinfo.lub", "stateiconinfo")) {
        std::vector<std::pair<i64, std::vector<std::string>>> rows;
        if (lt.descriptRows("StateIconList", "descript", rows)) {
            for (auto& r : rows) {
                if (r.first < 0 || r.second.empty()) continue;
                StatusDesc sd;
                sd.title = r.second.front();
                for (usize i = 1; i < r.second.size(); ++i) {
                    if (r.second[i] == "%s") continue;  // inline value placeholder, no standalone text
                    if (!sd.body.empty()) sd.body += '\n';
                    sd.body += r.second[i];
                }
                statusDesc_[static_cast<u32>(r.first)] = std::move(sd);
            }
        }
    }

    // Skill tree per job (greyed not-yet-learned skills), from skilltreeview.lub. That lub indexes a
    // `JOBID` enum + `SKID`; the original client injects JOBID from its EXE (it is NOT in any GRF lub
    // -- jobtbl is NPC-centric), so we inject the player job class ids here (values = official JobConst
    // / eAthena job ids) exactly like the original, then read SKILL_TREEVIEW_FOR_JOB[jobId].
    lt.injectEnum("JOBID", {
        {"JT_NOVICE", 0}, {"JT_SWORDMAN", 1}, {"JT_MAGICIAN", 2}, {"JT_ARCHER", 3},
        {"JT_ACOLYTE", 4}, {"JT_MERCHANT", 5}, {"JT_THIEF", 6}, {"JT_KNIGHT", 7},
        {"JT_PRIEST", 8}, {"JT_WIZARD", 9}, {"JT_BLACKSMITH", 10}, {"JT_HUNTER", 11},
        {"JT_ASSASSIN", 12}, {"JT_CRUSADER", 14}, {"JT_MONK", 15}, {"JT_SAGE", 16},
        {"JT_ROGUE", 17}, {"JT_ALCHEMIST", 18}, {"JT_BARD", 19}, {"JT_DANCER", 20},
        {"JT_SUPERNOVICE", 23}, {"JT_GUNSLINGER", 24}, {"JT_NINJA", 25}, {"JT_TAEKWON", 4046},
        {"JT_STAR", 4047}, {"JT_LINKER", 4049},
        {"JT_KNIGHT_H", 4008}, {"JT_PRIEST_H", 4009}, {"JT_WIZARD_H", 4010}, {"JT_BLACKSMITH_H", 4011},
        {"JT_HUNTER_H", 4012}, {"JT_ASSASSIN_H", 4013}, {"JT_CRUSADER_H", 4015}, {"JT_MONK_H", 4016},
        {"JT_SAGE_H", 4017}, {"JT_ROGUE_H", 4018}, {"JT_ALCHEMIST_H", 4019}, {"JT_BARD_H", 4020},
        {"JT_DANCER_H", 4021}, {"JT_SUPERNOVICE2", 4190},
        {"JT_RUNE_KNIGHT", 4054}, {"JT_WARLOCK", 4055}, {"JT_RANGER", 4056}, {"JT_ARCHBISHOP", 4057},
        {"JT_MECHANIC", 4058}, {"JT_GUILLOTINE_CROSS", 4059}, {"JT_ROYAL_GUARD", 4066},
        {"JT_SORCERER", 4067}, {"JT_MINSTREL", 4068}, {"JT_WANDERER", 4069}, {"JT_SURA", 4070},
        {"JT_GENETIC", 4071}, {"JT_SHADOW_CHASER", 4072}, {"JT_KAGEROU", 4211}, {"JT_OBORO", 4212},
        {"JT_REBELLION", 4215}, {"JT_DO_SUMMONER", 4218},
    });
    {   // A JOBID the list above doesn't know (JT_DRUID, JT_STAR2, ... in newer lubs) must not become a nil
        // table key -- that aborts the whole skilltreeview.lub ("table index is nil"). Unknown names get
        // their own negative id instead, which no player job ever matches.
        static const char kJobidFallback[] =
            "local n = -1000\n"
            "setmetatable(JOBID, {__index = function(t, k) n = n - 1; rawset(t, k, n); return n end})\n"
            // newer skilltreeview.lub ends with JobSkillTab.ChangeSkillTabName(...) calls (the EXE's tab
            // names); a no-op stub keeps the chunk from failing after the table is built
            "JobSkillTab = JobSkillTab or {}\n"
            "JobSkillTab.ChangeSkillTabName = JobSkillTab.ChangeSkillTabName or function() end\n";
        lt.run(reinterpret_cast<const u8*>(kJobidFallback), sizeof(kJobidFallback) - 1, "jobid_fallback");
    }
    if (runLub("skillinfoz/skillid.lub", "skillid")) {  // builds SKID (skill-id enum) the tree indexes
        lua_State* L = lt.L();
        lua_getglobal(L, "SKID");
        if (lua_istable(L, -1)) {
            lua_pushnil(L);
            while (lua_next(L, -2) != 0) {
                if (lua_type(L, -2) == LUA_TSTRING && lua_type(L, -1) == LUA_TNUMBER) {
                    const lua_Number id = lua_tonumber(L, -1);
                    if (id > 0 && id < 0x10000) skillInternal_.emplace(static_cast<u16>(id), lua_tostring(L, -2));
                }
                lua_pop(L, 1);
            }
        }
        lua_pop(L, 1);
    }
    runLub("skillinfoz/skilltreeview.lub", "skilltreeview");  // read the table even if a trailing call failed
    {
        std::vector<std::pair<i64, std::vector<i64>>> rows;
        if (lt.intSubValues("SKILL_TREEVIEW_FOR_JOB", rows)) {
            for (auto& r : rows) {
                if (r.first < 0) continue;
                std::vector<u16> ids;
                ids.reserve(r.second.size());
                for (i64 s : r.second)
                    if (s > 0 && s < 0x10000) ids.push_back(static_cast<u16>(s));
                if (!ids.empty()) skillTree_[static_cast<u32>(r.first)] = std::move(ids);
            }
        }
        skillTreeCells_.clear();
        std::vector<std::pair<i64, std::vector<std::pair<i64, i64>>>> cells;
        if (lt.intSubPairs("SKILL_TREEVIEW_FOR_JOB", cells))
            for (auto& r : cells) {
                if (r.first < 0) continue;
                auto& m = skillTreeCells_[static_cast<u32>(r.first)];
                for (auto& [cell, sid] : r.second)
                    if (cell >= 0 && cell < 0x10000 && sid > 0 && sid < 0x10000)
                        m[static_cast<u16>(sid)] = static_cast<u16>(cell);
            }
    }

    // World map boxes: worldtable_main[i] = { group, "map.rsw", x1, y1, x2, y2, WORLD_MSGID[MSI_*], "level" }.
    // The MSI_* message ids come from the EXE in the original; any MSI_ name stands for itself here, so
    // worldviewdata_language.lub fills WORLD_MSGID (display names) and the table lub resolves against it.
    worldMap_.clear();
    {
        static const char kMsiProxy[] =
            "setmetatable(_G, {__index = function(_, k) if type(k) == 'string' and k:sub(1, 4) == 'MSI_' then return k end end})";
        lt.run(reinterpret_cast<const u8*>(kMsiProxy), sizeof(kMsiProxy) - 1, "msi_proxy");
    }
    runLub("worldviewdata/worldviewdata_language.lub", "worldviewdata_language");
    if (runLub("worldviewdata/worldviewdata_table.lub", "worldviewdata_table")) {
        lua_State* L = lt.L();
        lua_getglobal(L, "worldtable_main");
        if (lua_istable(L, -1)) {
            for (int i = 1;; ++i) {
                lua_rawgeti(L, -1, i);
                if (!lua_istable(L, -1)) { lua_pop(L, 1); break; }
                auto field = [&](int k) -> std::string {
                    lua_rawgeti(L, -1, k);
                    std::string v = lua_isstring(L, -1) ? lua_tostring(L, -1) : "";
                    lua_pop(L, 1);
                    return v;
                };
                WorldArea a;
                a.map = field(2);
                if (const auto dot = a.map.rfind(".rsw"); dot != std::string::npos) a.map.resize(dot);
                a.x1 = std::atoi(field(3).c_str()); a.y1 = std::atoi(field(4).c_str());
                a.x2 = std::atoi(field(5).c_str()); a.y2 = std::atoi(field(6).c_str());
                a.level = field(8);
                a.title = field(7);
                lua_pop(L, 1);
                if (!a.map.empty() && a.x2 > a.x1 && a.y2 > a.y1) worldMap_.push_back(std::move(a));
            }
        }
        lua_pop(L, 1);
    }
    {
        static const char kNoProxy[] = "setmetatable(_G, nil)";
        lt.run(reinterpret_cast<const u8*>(kNoProxy), sizeof(kNoProxy) - 1, "msi_proxy_off");
    }

    loaded_ = !jobSprite_.empty() || !npcSprite_.empty() || !statusDesc_.empty() || !skillTree_.empty();
    return loaded_;
}

const std::string& GrfData::skillInternal(u16 skillId) const {
    auto it = skillInternal_.find(skillId);
    return it != skillInternal_.end() ? it->second : empty_;
}

const std::vector<u16>* GrfData::skillTree(u16 jobId) const {
    auto it = skillTree_.find(jobId);
    return it != skillTree_.end() ? &it->second : nullptr;
}

const GrfData::StatusDesc* GrfData::statusDesc(u32 efstId) const {
    auto it = statusDesc_.find(efstId);
    return it != statusDesc_.end() ? &it->second : nullptr;
}

const std::string& GrfData::jobSpriteName(u16 classId) const {
    auto it = jobSprite_.find(classId);
    return it != jobSprite_.end() ? it->second : empty_;
}

const std::string& GrfData::npcSpriteName(u32 classId) const {
    auto it = npcSprite_.find(classId);
    return it != npcSprite_.end() ? it->second : empty_;
}

}  // namespace uaro
