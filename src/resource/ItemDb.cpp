#include "resource/ItemDb.hpp"

#include <algorithm>

#include "resource/EmbeddedReference.hpp"

#include <cstdlib>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/Lang.hpp"
#include "core/Log.hpp"
#include "resource/CardIllust.hpp"
#include "resource/CardIllustKr.hpp"
#include "resource/LangText.hpp"
#include "resource/Vfs.hpp"

namespace uaro {

namespace {
// "유저인터페이스" in CP949 (the UI texture folder), as stored in the GRF index.
const std::string kUiDir = "\xc0\xaf\xc0\xfa\xc0\xce\xc5\xcd\xc6\xe4\xc0\xcc\xbd\xba";
} // namespace

std::unordered_map<u32, std::string> ItemDb::parseTable(const std::vector<u8>& bytes,
                                                        bool underscoreToSpace) {
    std::unordered_map<u32, std::string> out;
    const std::string s(bytes.begin(), bytes.end());
    usize pos = 0;
    while (pos < s.size()) {
        const usize nl = s.find('\n', pos);
        usize beg = pos;
        usize end = (nl == std::string::npos) ? s.size() : nl;
        pos = (nl == std::string::npos) ? s.size() : nl + 1;
        while (end > beg && s[end - 1] == '\r') --end;  // trim trailing CR
        if (end - beg < 3) continue;                    // too short to hold "id#"
        if (s[beg] == '/' && s[beg + 1] == '/') continue;  // comment line

        usize i = beg;
        u32 id = 0;
        bool anyDigit = false;
        while (i < end && s[i] >= '0' && s[i] <= '9') {
            id = id * 10 + static_cast<u32>(s[i] - '0');
            ++i;
            anyDigit = true;
        }
        if (!anyDigit || i >= end || s[i] != '#') continue;
        ++i;  // past the first '#'
        const usize h2 = s.find('#', i);
        if (h2 == std::string::npos || h2 >= end) continue;
        std::string val = s.substr(i, h2 - i);
        if (underscoreToSpace)
            for (char& c : val)
                if (c == '_') c = ' ';
        out[id] = std::move(val);
    }
    return out;
}

std::unordered_map<u32, std::string> ItemDb::parseDescTable(const std::vector<u8>& bytes) {
    // idnum2itemdesctable.txt: repeated blocks of
    //   <id>#            (id alone on its line, followed by '#')
    //   <description line>*   (may carry ^RRGGBB colour codes)
    //   #                (a line that is just '#' ends the block)
    std::unordered_map<u32, std::string> out;
    const std::string s(bytes.begin(), bytes.end());
    usize pos = 0;
    bool inEntry = false;
    u32 curId = 0;
    std::string acc;
    while (pos < s.size()) {
        const usize nl = s.find('\n', pos);
        usize beg = pos, end = (nl == std::string::npos) ? s.size() : nl;
        pos = (nl == std::string::npos) ? s.size() : nl + 1;
        while (end > beg && s[end - 1] == '\r') --end;  // trim trailing CR
        const std::string line = s.substr(beg, end - beg);
        if (!inEntry) {
            if (line.size() >= 2 && line[0] == '/' && line[1] == '/') continue;  // comment
            usize i = 0;
            u32 id = 0;
            bool d = false;
            while (i < line.size() && line[i] >= '0' && line[i] <= '9') {
                id = id * 10 + static_cast<u32>(line[i] - '0');
                ++i;
                d = true;
            }
            if (d && i < line.size() && line[i] == '#') {  // "<id>#" opens a block
                inEntry = true;
                curId = id;
                acc.clear();
            }
        } else if (line.find_last_not_of(" \t") == 0 && line[0] == '#') {  // closes the block
            out[curId] = acc;
            inEntry = false;
        } else {
            if (!acc.empty()) acc += '\n';
            acc += line;
        }
    }
    return out;
}

static const uaro::ref::Item* serverItem(uaro::u32 id);

struct ItemLook { std::uint32_t id; const char* res; };
const ItemLook* embeddedItemLooks(std::size_t& n);  // EmbeddedItemLooks.cpp (tools/gen_item_looks.py)

std::string ItemDb::langFolder(const std::string& code) { return langFolderName(code); }

void ItemDb::load(const Vfs& vfs, const std::string& lang) {
    folder_ = langFolder(lang);
    // Display NAMES: prefer the English table too (this GRF ships data/english/, data/french/,
    // data/german/… and the root table can be a non-English locale -> S. saw Italian/Spanish item
    // text). english/ first, root as the fallback. Resource (sprite) names are NOT localized, so they
    // stay on the root table.
    bool nameEng = true;
    auto nameBytes = vfs.read("data/english/idnum2itemdisplaynametable.txt");
    if (!nameBytes) { nameBytes = vfs.read("data/idnum2itemdisplaynametable.txt"); nameEng = false; }
    if (nameBytes) names_ = parseTable(nameEng ? langTextToUtf8(*nameBytes, "en") : *nameBytes, /*underscoreToSpace=*/true);
    if (auto b = vfs.read("data/idnum2itemresnametable.txt"))
        res_ = parseTable(*b, /*underscoreToSpace=*/false);
    // Descriptions: prefer the English table to match the (English) display names — this GRF's
    // default idnum2itemdesctable.txt is French (S.: "описание не на английском"). Fall back to the
    // default only if the english/ folder is absent.
    bool descEng = true;
    auto descBytes = vfs.read("data/english/idnum2itemdesctable.txt");
    if (!descBytes) { descBytes = vfs.read("data/idnum2itemdesctable.txt"); descEng = false; }
    if (descBytes) desc_ = parseDescTable(descEng ? langTextToUtf8(*descBytes, "en") : *descBytes);
    // Diagnostic (S.: "язык в описании итемов не английский"): show whether the ENGLISH table won or we
    // fell back to the (localised) root table. If descEng=0, this GRF has no data/english/ desc table.
    log::info("ItemDb: names from {} table, desc from {} table",
              nameEng ? "english" : "ROOT(localised)", descEng ? "english" : "ROOT(localised)");
    // Card-slot counts: "itemid#count#" table, same shape as the name table (S.: show "[N]" slots).
    if (auto b = vfs.read("data/itemslotcounttable.txt"))
        for (const auto& [id, val] : parseTable(*b, /*underscoreToSpace=*/false)) {
            const int n = std::atoi(val.c_str());
            if (n > 0) slots_[id] = n;
        }
    // The server's own slot counts (addons.zip) over the content's.
    if (auto b = vfs.read("data/english/itemslotcounttable.txt"))
        for (const auto& [id, val] : parseTable(*b, /*underscoreToSpace=*/false)) {
            const int n = std::atoi(val.c_str());
            if (n > 0) slots_[id] = n;
            else slots_.erase(id);
        }
    // Merge GRO.grf's tables so items present only in GRO (newer/custom, ~2300 ids that data.grf's
    // tables miss) still get a display name + icon resource -> their inventory/shop icons resolve
    // (S.: "GRO.grf - подтяни ещё иконки предметов"). readFrom targets ONLY the GRO source; emplace
    // keeps the primary (data.grf) entry on overlap and fills the gaps.
    auto mergeGro = [&](std::unordered_map<u32, std::string>& dst, const char* vpath, bool us) {
        if (auto b = vfs.readFrom(ContentSource::Gro, vpath))
            for (auto& kv : parseTable(*b, us)) dst.emplace(kv.first, kv.second);
    };
    mergeGro(names_, "data/idnum2itemdisplaynametable.txt", /*underscoreToSpace=*/true);
    mergeGro(res_, "data/idnum2itemresnametable.txt", /*underscoreToSpace=*/false);
    // Renewal backports the content tables lack (S. 2026-12-06: Eden Group Mark drew as a Jellopy): the icon names
    // the uaRO HD build found for the server's items (EmbeddedItemLooks.cpp). Taken only when the icon file is in
    // the content (server-items.grf), otherwise the item keeps the stand-in of its type.
    {
        std::size_t n = 0, added = 0, noFile = 0;
        const ItemLook* looks = embeddedItemLooks(n);
        for (std::size_t i = 0; i < n; ++i) {
            if (res_.count(looks[i].id)) continue;
            if (!vfs.exists("data/texture/" + kUiDir + "/item/" + looks[i].res + ".bmp")) { ++noFile; continue; }
            res_[looks[i].id] = looks[i].res;
            ++added;
        }
        log::info("ItemDb: {} server item icons added from the embedded table, {} with no icon file in the content",
                  added, noFile);
    }
    if (auto b = vfs.readFrom(ContentSource::Gro, "data/english/idnum2itemdesctable.txt"))
        for (auto& kv : parseDescTable(langTextToUtf8(*b, "en"))) desc_.emplace(kv.first, kv.second);
    if (auto b = vfs.readFrom(ContentSource::Gro, "data/itemslotcounttable.txt"))
        for (auto& [id, val] : parseTable(*b, false)) {
            const int n = std::atoi(val.c_str());
            if (n > 0) slots_.emplace(id, n);
        }

    // Card prefixes (S.: inserted cards prefix the item name). "cardId#Prefix#" table, prefer the
    // english/ folder to match the english display names; fall back to the root, then merge GRO.
    if (auto b = vfs.read("data/english/cardprefixnametable.txt"))
        cardPrefix_ = parseTable(langTextToUtf8(*b, "en"), /*underscoreToSpace=*/true);
    if (cardPrefix_.empty())
        if (auto b = vfs.read("data/cardprefixnametable.txt"))
            cardPrefix_ = parseTable(*b, /*underscoreToSpace=*/true);
    if (auto b = vfs.readFrom(ContentSource::Gro, "data/english/cardprefixnametable.txt"))
        for (auto& kv : parseTable(*b, true)) cardPrefix_.emplace(kv.first, kv.second);

    // Unidentified items' generic names (S. 22.12: shown as "Unknown <generic>")
    unidNames_.clear();
    if (auto b = vfs.read("data/english/num2itemdisplaynametable.txt")) unidNames_ = parseTable(langTextToUtf8(*b, "en"), true);
    if (unidNames_.empty())
        if (auto b = vfs.read("data/num2itemdisplaynametable.txt")) unidNames_ = parseTable(*b, true);
    // The UI language's own tables over the English ones (S. 22.12): what they lack stays English.
    if (!folder_.empty()) {
        const std::string dir = "data/" + folder_ + "/";
        usize nN = 0, nD = 0, nP = 0;
        if (auto b = vfs.read(dir + "idnum2itemdisplaynametable.txt"))
            for (auto& [id, v] : parseTable(langTextToUtf8(*b, lang), true))
                if (!v.empty()) names_[id] = std::move(v), ++nN;
        if (auto b = vfs.read(dir + "idnum2itemdesctable.txt"))
            for (auto& [id, v] : parseDescTable(langTextToUtf8(*b, lang)))
                if (!v.empty()) desc_[id] = std::move(v), ++nD;
        if (auto b = vfs.read(dir + "num2itemdisplaynametable.txt"))
            for (auto& [id, v] : parseTable(langTextToUtf8(*b, lang), true))
                if (!v.empty()) unidNames_[id] = std::move(v);
        if (auto b = vfs.read(dir + "cardprefixnametable.txt"))
            for (auto& [id, v] : parseTable(langTextToUtf8(*b, lang), true))
                if (!v.empty()) cardPrefix_[id] = std::move(v), ++nP;
        log::info("ItemDb: '{}' from {}: {} names, {} descriptions, {} card prefixes", lang, dir, nN, nD, nP);
    }
    log::info("ItemDb: {} item names, {} icon resnames, {} descriptions, {} slotted, {} card prefixes",
              names_.size(), res_.size(), desc_.size(), slots_.size(), cardPrefix_.size());
    // What the NPC shops sell that this content does not know (S. 2026-11-23: the Advanced Potion Merchant):
    // the ids with no display name or no icon in the GRF tables, with the server's name and a shop selling them.
    if (!names_.empty()) {
        std::size_t n = 0;
        const ref::ShopItem* shop = ref::shopItems(n);
        int noName = 0, noIcon = 0;
        for (std::size_t i = 0; i < n; ++i) {
            const u32 id = shop[i].item;
            const bool hasName = names_.count(id) != 0, hasIcon = res_.count(id) != 0;
            if (hasName && hasIcon) continue;
            noName += hasName ? 0 : 1;
            noIcon += hasIcon ? 0 : 1;
            const ref::Item* si = serverItem(id);
            log::info("ItemDb: shop item {} '{}' lacks {}{}{} in the content -- sold by {}", id, si ? si->name : "?",
                      hasName ? "" : "a name", (!hasName && !hasIcon) ? " and " : "", hasIcon ? "" : "an icon",
                      shop[i].where);
        }
        log::info("ItemDb: {} of {} NPC shop items lack a name, {} an icon in the content", noName, n, noIcon);
    }
}

// The server's own item (resource/EmbeddedReference.cpp) for one the client's content does not know -- a renewal
// backport the GRF has no name for (S. 2026-11-23: the Advanced Potion Merchant's 11621-11624 showed "#11621").
static const ref::Item* serverItem(u32 id) {
    std::size_t n = 0;
    const ref::Item* all = ref::items(n);
    const ref::Item* e = all + n;
    const ref::Item* it = std::lower_bound(all, e, id, [](const ref::Item& m, u32 v) { return m.id < v; });
    return (it != e && it->id == id) ? it : nullptr;
}
static std::string fallbackName(u32 id) {
    const ref::Item* it = serverItem(id);
    return it ? std::string(it->name) : "#" + std::to_string(id);
}

std::string ItemDb::nameWithCards(u32 id, const u16 cards[4]) const {
    // Raw display name (WITHOUT the "[N]" slot suffix, which must stay at the very end).
    const auto it = names_.find(id);
    std::string raw = (it != names_.end() && !it->second.empty()) ? it->second : fallbackName(id);
    // A named item (brewed 0x00FE / forged 0x00FF) has no card slots -- its card fields hold the maker (S. 2026-11-23:
    // "на варенных потах слот [3] не нужен").
    const bool named = cards && (cards[0] == 0x00FE || cards[0] == 0x00FF);
    const int sl = named ? 0 : slots(id);
    // Collect card PREFIX words in slot order, counting repeats of the SAME word so N identical cards
    // become a Double/Triple/Quadruple multiplier (S.: "должно быть Double/Triple"). Grouped by WORD
    // (not card id) so two different "Lucky" cards still read "Double Lucky". First-seen order kept.
    // (Postfix cards intentionally do NOTHING — S.: "постфикс не нужен совсем".)
    std::vector<std::pair<std::string, int>> pre;
    // card[0] == 0x00FE/0x00FF marks a forged/named item (the slots then encode the smith's char id,
    // element and star crumbs, NOT real cards) -> never treat those as prefix cards.
    if (cards && cards[0] != 0x00FE && cards[0] != 0x00FF) {
        for (int i = 0; i < 4; ++i) {
            const u16 c = cards[i];
            if (c == 0) continue;
            const auto pit = cardPrefix_.find(c);
            if (pit == cardPrefix_.end() || pit->second.empty()) continue;
            const std::string& w = pit->second;
            bool bumped = false;
            for (auto& p : pre)
                if (p.first == w) { ++p.second; bumped = true; break; }
            if (!bumped) pre.push_back({w, 1});
        }
    }
    auto mult = [](int n) -> const char* {
        return n == 2 ? "Double " : n == 3 ? "Triple " : n == 4 ? "Quadruple " : "";
    };
    std::string prefix;
    for (const auto& [w, n] : pre) {
        if (!prefix.empty()) prefix += ' ';
        prefix += mult(n);  // "" for a single card
        prefix += w;
    }
    // A forged weapon (card[0] 0x00FF): card[1] = (star crumbs * 5) << 8 | element, as uOK's itemName reads it
    // (S. 22.11). "Very Strong" per crumb, then the element.
    if (cards && cards[0] == 0x00FF) {
        const int stars = (cards[1] >> 8) / 5;
        static const char* const kForgeElem[] = {"", "Water", "Earth", "Fire", "Wind"};
        const int elem = (cards[1] & 0xFF) % 10;
        std::string forged;
        for (int i = 0; i < stars && i < 3; ++i) forged += "Very ";
        if (stars > 0) forged += "Strong";
        if (elem >= 1 && elem <= 4) {
            if (!forged.empty()) forged += ' ';
            forged += kForgeElem[elem];
        }
        prefix = forged;
    }
    std::string out;
    if (!prefix.empty()) out = prefix + " ";
    out += raw;
    if (sl > 0) out += " [" + std::to_string(sl) + "]";
    return out;
}

static std::string lowerAscii(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}

// A name as it stands in a chat link: no brackets of its own ("[Not For Sale] Blade"), no slot suffix.
static std::string linkForm(std::string s) {
    if (const auto b = s.rfind(" ["); b != std::string::npos && s.back() == ']') s.resize(b);
    std::string o;
    for (char c : s)
        if (c != '"') o += c == '[' ? '(' : c == ']' ? ')' : c;
    while (!o.empty() && o.back() == ' ') o.pop_back();
    return o;
}

u32 ItemDb::idByName(const std::string& name) const {
    if (byName_.empty()) {
        // A thing with slots by "name [n]", one without by the bare name, as linkName writes them; the bare name finds
        // one with slots too if there is none without. Of several alike the lowest id. The client's own names come
        // first, then the server's: a link from a client in another language.
        using Names = std::unordered_map<std::string, u32>;
        auto low = [](Names& into, const std::string& key, u32 id) {
            const auto r = into.emplace(key, id);
            if (!r.second && id < r.first->second) r.first->second = id;
        };
        Names bare, server, serverBare;
        auto put = [&](const std::string& nm, u32 id, Names& exact, Names& loose) {
            const std::string key = lowerAscii(linkForm(nm));
            if (key.empty()) return;
            const int sl = slots(id);
            low(exact, sl > 0 ? key + " [" + std::to_string(sl) + "]" : key, id);
            if (sl > 0) low(loose, key, id);
        };
        for (const auto& [id, nm] : names_) put(nm, id, byName_, bare);
        std::size_t n = 0;
        const ref::Item* const t = ref::items(n);
        for (std::size_t i = 0; i < n; ++i)
            if (t[i].name) put(t[i].name, t[i].id, server, serverBare);
        for (const Names* m : {&bare, &server, &serverBare}) byName_.insert(m->begin(), m->end());
    }
    std::string k = lowerAscii(name);
    while (!k.empty() && k.back() == ' ') k.pop_back();
    auto it = byName_.find(k);
    if (it == byName_.end()) it = byName_.find(lowerAscii(linkForm(name)));
    return it != byName_.end() ? it->second : 0;
}

std::string ItemDb::linkName(u32 id) const {
    const ref::Item* const si = serverItem(id);
    std::string nm = linkForm(si && si->name ? std::string(si->name) : name(id));
    if (const int sl = slots(id); sl > 0) nm += " [" + std::to_string(sl) + "]";
    return nm;
}

int ItemDb::slots(u32 id) const {
    const auto it = slots_.find(id);
    if (it != slots_.end()) return it->second;
    if (names_.count(id) == 0)  // not in the content at all: the server's slots
        if (const ref::Item* si = serverItem(id)) return si->slots;
    return 0;
}

std::string ItemDb::description(u32 id) const {
    const auto it = desc_.find(id);
    if (it != desc_.end()) return it->second;
    // No description in the content (a renewal backport, S. 2026-11-24 "возьми список с сервера"): one made from the
    // server's item_db -- what the item does in words, then its numbers.
    const ref::Item* si = serverItem(id);
    if (!si) return {};
    static const char* const kType[13] = {"Healing item", "?", "Usable item", "Etc", "Weapon", "Armor", "Card", "Pet egg",
                                          "Pet armor", "?", "Ammunition", "Usable item", "?"};
    std::string d;
    if (si->effect && si->effect[0]) {
        std::string e = si->effect;
        for (std::size_t p = 0; (p = e.find("; ", p)) != std::string::npos;) e.replace(p, 2, "\n");
        d += e + "\n";
    }
    d += std::string("Class: ") + (si->type < 13 ? kType[si->type] : "?") + "\n";
    if (si->atk) d += "Attack: " + std::to_string(si->atk) + "\n";
    if (si->def) d += "Defense: " + std::to_string(si->def) + "\n";
    if (si->elv) d += "Required level: " + std::to_string(si->elv) + "\n";
    d += "Weight: " + std::to_string(si->weight / 10) + (si->weight % 10 ? "." + std::to_string(si->weight % 10) : "");
    return d;
}

std::string ItemDb::name(u32 id) const {
    const auto it = names_.find(id);
    std::string nm = (it != names_.end() && !it->second.empty()) ? it->second : fallbackName(id);
    if (const int s = slots(id); s > 0) nm += " [" + std::to_string(s) + "]";  // RO slot suffix (S.)
    return nm;
}

std::string ItemDb::iconPath(u32 id) const {
    auto it = res_.find(id);
    if (it == res_.end() || it->second.empty()) {
        // no icon in the content: a stand-in of the server item's type (a potion's for a potion, ...), better
        // than an empty slot (S. 2026-11-23); the real icon comes with the content's itemresnametable
        const ref::Item* si = serverItem(id);
        if (!si) return {};
        static const u32 kStandIn[13] = {501, 501, 601, 909, 1201, 2301, 4001, 9001, 10001, 909, 1750, 601, 909};
        it = res_.find(si->type < 13 ? kStandIn[si->type] : 909);
        if (it == res_.end() || it->second.empty()) return {};
    }
    return "data/texture/" + kUiDir + "/item/" + it->second + ".bmp";
}

std::string ItemDb::collectionPath(u32 id) const {
    const auto it = res_.find(id);
    if (it == res_.end() || it->second.empty()) return {};
    // CLASSIC path where the item-info collection art actually ships (uaro.zip:
    // data/texture/<유저인터페이스>/collection/<resname>.bmp — same folder as the item icon at .../item/,
    // which loads fine). S. 2026-07-27: "в инфо не грузятся картинки из uaro.zip" — the old flat
    // data/texture/collection/ path (an HD texture_x4 reroot) didn't match uaro.zip. That flat path is
    // now tried as a FALLBACK (collectionPathHd) so the HD pack still works.
    return "data/texture/" + kUiDir + "/collection/" + it->second + ".bmp";
}

std::string ItemDb::collectionPathHd(u32 id) const {
    const auto it = res_.find(id);
    if (it == res_.end() || it->second.empty()) return {};
    // The HD pack (texture_x4) reroots the collection art flat at data/texture/collection/<resname>.
    // Fallback after the classic <유저인터페이스>/collection/ path above.
    return "data/texture/collection/" + it->second + ".bmp";
}

std::string ItemDb::cardImagePath(u32 id) const {
    const auto it = res_.find(id);
    if (it == res_.end() || it->second.empty()) return {};
    // Card illustrations live under <유저인터페이스>/cardbmp/<resname>.bmp (roBrowser CardIllustration.js:
    // INTERFACE_PATH + 'cardbmp/' + illustResourcesName + '.bmp'); the pack ships 1168 as .webp there.
    return "data/texture/" + kUiDir + "/cardbmp/" + it->second + ".bmp";
}

std::string ItemDb::cardIllustPath(u32 id) const {
    // The real card illustration is named after the DROPPING MONSTER's sprite, NOT the item resname
    // (Swordfish Card 4089 -> ill_sword_fish_card, from mob SWORD_FISH). cardIllustSprite() gives the
    // base sprite from the mob_db-derived table; the file is cardbmp/ill_<sprite>_card.bmp.
    if (const char* spr = cardIllustSprite(id))
        return "data/texture/" + kUiDir + "/cardbmp/ill_" + spr + "_card.bmp";
    return {};
}

std::string ItemDb::cardIllustKrPath(u32 id) const {
    // the classic cards are named after the Korean card name, underscores dropped (Lunatic Card 4006 ->
    // cardbmp/루나틱카드.bmp; S. 22.12); CardIllustKr.cpp from tools/gen_card_illust_kr.py
    if (const char* kr = cardIllustKr(id)) return "data/texture/" + kUiDir + "/cardbmp/" + kr + ".bmp";
    return {};
}


namespace {
// English (lower case) -> idesc.* key, longest first so "weapon class" wins over "class"
const std::pair<const char*, const char*> kDescLabels[] = {
    {"required base level", "idesc.reqlevel"},
    {"applicable jobs", "idesc.jobs"},
    {"attack strength", "idesc.atk"},
    {"applicable job", "idesc.jobs"},
    {"required level", "idesc.reqlevel"},
    {"required lvl.", "idesc.reqlevel"},
    {"head position", "idesc.location"},
    {"required lvl", "idesc.reqlevel"},
    {"required lv.", "idesc.reqlevel"},
    {"weapon class", "idesc.wclass"},
    {"weapon level", "idesc.wlevel"},
    {"defense rate", "idesc.def"},
    {"required lv", "idesc.reqlevel"},
    {"weapon type", "idesc.wclass"},
    {"compound on", "idesc.compound"},
    {"item class", "idesc.class"},
    {"weapon lvl", "idesc.wlevel"},
    {"weapon lv.", "idesc.wlevel"},
    {"weapon lv", "idesc.wlevel"},
    {"location", "idesc.location"},
    {"position", "idesc.location"},
    {"property", "idesc.element"},
    {"defence", "idesc.def"},
    {"defense", "idesc.def"},
    {"element", "idesc.element"},
    {"weight", "idesc.weight"},
    {"attack", "idesc.atk"},
    {"class", "idesc.class"},
    {"slots", "idesc.slot"},
    {"jobs", "idesc.jobs"},
    {"type", "idesc.class"},
    {"matk", "idesc.matk"},
    {"slot", "idesc.slot"},
    {"job", "idesc.jobs"},
    {"def", "idesc.def"},
    {"atk", "idesc.atk"},
};
const std::pair<const char*, const char*> kDescValues[] = {
    {"one-handed staff", "idesc.staff"},
    {"one handed staff", "idesc.staff"},
    {"one handed sword", "idesc.sword"},
    {"all transcendent job classes", "idesc.alltrans"},
    {"all transcendent classes", "idesc.alltrans"},
    {"all transcendent jobs", "idesc.alltrans"},
    {"transcendent classes", "idesc.transcendent"},
    {"musical instrument", "idesc.instrument"},
    {"transcendent jobs", "idesc.transcendent"},
    {"two-handed sword", "idesc.sword2"},
    {"two handed sword", "idesc.sword2"},
    {"one-handed sword", "idesc.sword"},
    {"two-handed spear", "idesc.spear2"},
    {"two handed spear", "idesc.spear2"},
    {"two-handed staff", "idesc.staff2"},
    {"two handed staff", "idesc.staff2"},
    {"grenade launcher", "idesc.grenade"},
    {"all transcendent", "idesc.alltrans"},
    {"throwing weapon", "idesc.throwing"},
    {"cute pet armor", "idesc.petarmor"},
    {"two-handed axe", "idesc.axe2"},
    {"two handed axe", "idesc.axe2"},
    {"one-handed axe", "idesc.axe"},
    {"huuma shuriken", "idesc.huuma"},
    {"transcendent", "idesc.transcendent"},
    {"monster egg", "idesc.egg"},
    {"taming item", "idesc.taming"},
    {"gatling gun", "idesc.gatling"},
    {"all classes", "idesc.alljobs"},
    {"instrument", "idesc.instrument"},
    {"projectile", "idesc.ammo"},
    {"head gear", "idesc.headgear"},
    {"accessory", "idesc.accessory"},
    {"pet armor", "idesc.petarmor"},
    {"every job", "idesc.alljobs"},
    {"headgear", "idesc.headgear"},
    {"footgear", "idesc.shoes"},
    {"revolver", "idesc.revolver"},
    {"all jobs", "idesc.alljobs"},
    {"costume", "idesc.costume"},
    {"pet egg", "idesc.egg"},
    {"garment", "idesc.garment"},
    {"manteau", "idesc.garment"},
    {"knuckle", "idesc.knuckle"},
    {"shotgun", "idesc.shotgun"},
    {"neutral", "idesc.neutral"},
    {"all job", "idesc.alljobs"},
    {"classes", "idesc.classword"},
    {"helmet", "idesc.headgear"},
    {"armour", "idesc.armor"},
    {"shield", "idesc.shield"},
    {"weapon", "idesc.weapon"},
    {"dagger", "idesc.dagger"},
    {"middle", "idesc.middle"},
    {"poison", "idesc.poison"},
    {"shadow", "idesc.shadow"},
    {"undead", "idesc.undead"},
    {"except", "idesc.except"},
    {"bullet", "idesc.bullet"},
    {"pistol", "idesc.revolver"},
    {"bottom", "idesc.lower"},
    {"armor", "idesc.armor"},
    {"shoes", "idesc.shoes"},
    {"arrow", "idesc.arrow"},
    {"sword", "idesc.sword"},
    {"spear", "idesc.spear"},
    {"staff", "idesc.staff"},
    {"katar", "idesc.katar"},
    {"huuma", "idesc.huuma"},
    {"rifle", "idesc.rifle"},
    {"upper", "idesc.upper"},
    {"lower", "idesc.lower"},
    {"water", "idesc.water"},
    {"earth", "idesc.earth"},
    {"ghost", "idesc.ghost"},
    {"class", "idesc.classword"},
    {"card", "idesc.card"},
    {"helm", "idesc.headgear"},
    {"mace", "idesc.mace"},
    {"claw", "idesc.knuckle"},
    {"whip", "idesc.whip"},
    {"book", "idesc.book"},
    {"fire", "idesc.fire"},
    {"wind", "idesc.wind"},
    {"holy", "idesc.holy"},
    {"dark", "idesc.shadow"},
    {"only", "idesc.only"},
    {"jobs", "idesc.jobsword"},
    {"axe", "idesc.axe"},
    {"rod", "idesc.staff"},
    {"bow", "idesc.bow"},
    {"mid", "idesc.middle"},
    {"all", "idesc.alljobs"},
    {"top", "idesc.upper"},
    {"and", "idesc.and"},
    {"job", "idesc.jobsword"},
};

char lowerAscii(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }
bool wordChar(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'); }
// `w` (lower case) at s[i], case-insensitively, as whole words
bool wordAt(const std::string& s, std::size_t i, const char* w) {
    std::size_t n = 0;
    for (; w[n]; ++n)
        if (i + n >= s.size() || lowerAscii(s[i + n]) != w[n]) return false;
    if (i > 0 && wordChar(s[i - 1])) return false;
    return i + n >= s.size() || !wordChar(s[i + n]);
}
// A label at s[i] followed by spaces and ':': its key, `end` past the ':'
const char* labelAt(const std::string& s, std::size_t i, std::size_t& end) {
    for (const auto& [w, key] : kDescLabels) {
        if (!wordAt(s, i, w)) continue;
        std::size_t j = i + std::char_traits<char>::length(w);
        while (j < s.size() && (s[j] == ' ' || s[j] == '\t')) ++j;
        if (j < s.size() && s[j] == ':') {
            end = j + 1;
            return key;
        }
    }
    return nullptr;
}
std::string trOr(const char* key, const std::string& english) {
    std::string t = tr(key);
    return t == key ? english : t;
}
// `jobsCont`: this line may go on from a "Jobs:" line ("All Jobs" / "except Novice" on the next one)
std::string localizeLine(const std::string& line, bool& jobsCont) {
    std::size_t start = 0;
    while (start < line.size() && (line[start] == ' ' || line[start] == '\t')) ++start;
    std::size_t end = 0;
    const char* first = labelAt(line, start, end);
    if (!first) {
        // the next line of a job list ("except Novice", "Merchant and Thief Classes"): every word a capitalised name
        // or one of ours; a line of prose ("A hefty book with ...") stays as written
        const bool cont = jobsCont;
        jobsCont = false;
        if (!cont) return line;
        for (std::size_t i = start; i < line.size();) {
            if (!wordChar(line[i])) {
                ++i;
                continue;
            }
            bool ours = false;
            for (const auto& [w, key] : kDescValues)
                if (wordAt(line, i, w)) {
                    ours = true;
                    break;
                }
            if (!ours && !(line[i] >= 'A' && line[i] <= 'Z')) return line;
            while (i < line.size() && wordChar(line[i])) ++i;
        }
    }
    jobsCont = false;
    std::string out = line.substr(0, start);
    for (std::size_t i = start; i < line.size();) {
        if (const char* key = labelAt(line, i, end)) {
            jobsCont = std::string_view(key) == "idesc.jobs";
            const std::string t = tr(key);
            out += t == key ? line.substr(i, end - i) : t + ":";
            i = end;
            if (t != key && i < line.size() && line[i] != ' ' && line[i] != '\t') out += ' ';  // "Jobs:Ninja"
            continue;
        }
        const char* vkey = nullptr;
        std::size_t vlen = 0;
        for (const auto& [w, key] : kDescValues)
            if (wordAt(line, i, w)) {
                vkey = key;
                vlen = std::char_traits<char>::length(w);
                break;
            }
        if (vkey) {
            out += trOr(vkey, line.substr(i, vlen));
            i += vlen;
            continue;
        }
        const std::size_t w0 = i;  // the rest of this word as written (a job name, a number)
        if (wordChar(line[i]))
            while (i < line.size() && wordChar(line[i])) ++i;
        else
            ++i;
        out.append(line, w0, i - w0);
    }
    return out;
}
}  // namespace

std::string localizeItemDesc(const std::string& text) {
    if (tr("idesc.weight") == "idesc.weight") return text;  // no keys in this language: the English as it is
    std::string out;
    out.reserve(text.size() + 64);
    std::size_t p = 0;
    bool jobsCont = false;
    for (;;) {
        const std::size_t nl = text.find('\n', p);
        out += localizeLine(text.substr(p, nl == std::string::npos ? std::string::npos : nl - p), jobsCont);
        if (nl == std::string::npos) break;
        out += '\n';
        p = nl + 1;
    }
    return out;
}

} // namespace uaro
