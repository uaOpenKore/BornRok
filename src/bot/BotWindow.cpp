#include "bot/BotWindow.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>

#include "bot/BotOptions.hpp"
#include "bot/EmbeddedKore.hpp"
#include "bot/EmbeddedNames.hpp"
#include "bot/EmbeddedSkills.hpp"
#include "core/Lang.hpp"
#include "core/Log.hpp"
#include "render/SpriteBatch.hpp"
#include "resource/EmbeddedReference.hpp"
#include "ui/Font.hpp"

namespace uaro::bot {

namespace stdfs = std::filesystem;
using ui::rgba;
namespace col = ui::color;

namespace {
constexpr const char* kMenuTitle = "\x01";  // the value of a menu line that is only a group's title
constexpr float kRow = 24.0f, kSide = 132.0f;
constexpr float kText = 0.95f, kLogText = 0.9f;

enum Section { Fight, Monsters, Skills, Healing, Items, Map, Safety, Town, Macros, Plugins, All, Files, Log, SectionN };
struct SectionName { const char *en, *ru; };
constexpr SectionName kSections[SectionN] = {
    {"Fight", "Бой"},          {"Monsters", "Монстры"}, {"Skills", "Умения"},       {"Healing", "Лечение"},
    {"Items", "Предметы"},     {"Map", "Карта"},        {"Safety", "Безопасность"}, {"Storage, shops", "Склад, магазин"},
    {"Macros", "Макросы"},     {"Plugins", "Плагины"},  {"All settings", "Все настройки"},
    {"Files", "Файлы"},        {"Log", "Журнал"}};

// The account of config.txt: it stays where it is, whatever file is loaded or saved.
constexpr const char* kPrivate[] = {"master",        "server",       "username",       "password",     "loginPinCode",
                                    "char",          "adminPassword", "bProxy",        "bProxy_login", "bProxy_password",
                                    "secureAdminPassword", "storageAuto_password"};

std::string lower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}
bool contains(const std::string& where, const std::string& what) {
    return what.empty() || lower(where).find(lower(what)) != std::string::npos;
}
std::string arg(const std::vector<std::string>& a, usize i, const char* def) { return i < a.size() ? a[i] : def; }
std::vector<std::string> withArg(std::vector<std::string> a, usize i, const std::string& v) {
    while (a.size() <= i) a.push_back("0");
    a[i] = v.empty() ? "0" : v;
    return a;
}
bool number(const std::string& s) {
    usize i = !s.empty() && s[0] == '-' ? 1 : 0;
    return i < s.size() && s.find_first_not_of("0123456789", i) == std::string::npos;
}
// one word: the numbers of a list are separated by spaces
std::string word(std::string s) {
    std::erase_if(s, [](char c) { return static_cast<unsigned char>(c) <= ' '; });
    return s;
}
bool readFile(const stdfs::path& p, std::string& out) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    std::ostringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    return true;
}
// A cut-off write must not leave half a file.
bool writeFile(const stdfs::path& p, const std::string& s) {
    stdfs::path tmp = p;
    tmp += ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        f.write(s.data(), static_cast<std::streamsize>(s.size()));
        f.flush();
        if (!f) return false;
    }
    std::error_code ec;
    stdfs::rename(tmp, p, ec);
    return !ec;
}
stdfs::path u8path(const std::string& s) {
    return stdfs::path(std::u8string(s.begin(), s.end()));
}
}  // namespace

int BotWindow::sectionCount() { return SectionN; }

// ---- files ----------------------------------------------------------------------------------------------------------

void BotWindow::open(const std::string& dataDir, const std::string& charName, unsigned charId) {
    open_ = true;
    const std::string tail = " (" + std::to_string(charId) + ")";
    if (loaded_ && root_ == dataDir + "/bot" && who_.ends_with(tail)) return;
    root_ = dataDir + "/bot";
    who_.clear();
    std::error_code ec;
    for (auto it = stdfs::directory_iterator(u8path(root_ + "/chars"), ec); !ec && it != stdfs::directory_iterator(); it.increment(ec)) {
        const std::u8string u = it->path().filename().u8string();
        const std::string name(u.begin(), u.end());
        if (name.ends_with(tail)) who_ = name;  // the number stays when a character is renamed
    }
    if (who_.empty()) {
        for (const char c : charName)
            who_ += static_cast<unsigned char>(c) < 32 || std::string_view("<>:\"/\\|?*").find(c) != std::string_view::npos ? '_' : c;
        who_ += tail;
    }
    dir_ = root_ + "/chars/" + who_ + "/control";
    docName_.clear(), focus_.clear(), expanded_.clear(), menu_ = {};
    readAll();
    loaded_ = true;
    if (section_ == Macros || section_ == Files) goTo(section_);
}

// The settings of another character of this computer, copied into this one's.
void BotWindow::otherChars(float right, float y) {
    std::vector<std::string> labels, values;
    std::error_code ec;
    for (auto it = stdfs::directory_iterator(u8path(root_ + "/chars"), ec); !ec && it != stdfs::directory_iterator(); it.increment(ec)) {
        const std::u8string u = it->path().filename().u8string();
        const std::string name(u.begin(), u.end());
        std::error_code e2;
        if (name != who_ && stdfs::exists(it->path() / "control" / "config.txt", e2)) values.push_back(name);
    }
    std::sort(values.begin(), values.end(), [](const std::string& a, const std::string& b) { return lower(a) < lower(b); });
    for (const std::string& v : values) labels.push_back("   " + v.substr(0, v.rfind(" (")));
    labels.insert(labels.begin(), values.empty() ? L("No other character has settings yet", "У других персонажей пока нет настроек")
                                                 : L("Take the settings of", "Взять настройки у"));
    values.insert(values.begin(), kMenuTitle);
    focus_.clear();
    menu_ = {"chars", right - 260.0f, y, 260.0f, std::move(labels), std::move(values), 0, true, [this](const std::string& v) {
                 if (loadFrom(root_ + "/chars/" + v))
                     say(L("Settings taken from ", "Взяты настройки: ") + v.substr(0, v.rfind(" (")) + L(". Press Apply to keep them.", ". Нажмите «Применить», чтобы оставить их."));
             }};
}

void BotWindow::close() {
    storeDocKeep();
    open_ = false;
    focus_.clear();
    menu_ = {};
}

void BotWindow::readAll() {
    files_.clear();
    std::size_t n = 0;
    const KoreDefault* d = koreDefaults(n);
    for (std::size_t i = 0; i < n; ++i) {
        FileText f{d[i].name, std::string(d[i].text), false};
        std::string own;
        // <data>/bot/control: the one set of settings for everybody of 0.0.895 - 0.0.896, a new character starts with it
        if (readFile(u8path(dir_) / f.name, own) || readFile(u8path(root_ + "/control") / f.name, own)) f.text = std::move(own);
        files_.push_back(std::move(f));
    }
    parseAll();
}

void BotWindow::parseAll() {
    config_.parse(file("config.txt")->text);
    sys_.parse(file("sys.txt")->text);
    mons_.parse(file("mon_control.txt")->text);
    items_.parse(file("items_control.txt")->text);
    pickup_.parse(file("pickupitems.txt")->text);
    prio_.parse(file("priority.txt")->text);
}

BotWindow::FileText* BotWindow::file(const std::string& name) {
    for (FileText& f : files_)
        if (f.name == name) return &f;
    return nullptr;
}

void BotWindow::touch(const std::string& name) {
    FileText* f = file(name);
    if (!f) return;
    if (name == "config.txt") f->text = config_.str();
    else if (name == "sys.txt") f->text = sys_.str();
    else if (name == "mon_control.txt") f->text = mons_.str();
    else if (name == "items_control.txt") f->text = items_.str();
    else if (name == "pickupitems.txt") f->text = pickup_.str();
    else if (name == "priority.txt") f->text = prio_.str();
    f->dirty = true;
}

void BotWindow::touchAll() {
    for (FileText& f : files_) f.dirty = true;
}

void BotWindow::setOpt(const std::string& key, const std::string& value) {
    config_.set(key, value);
    touch("config.txt");
}

// Changes stay in the window until Apply writes them; Cancel goes back to what is in the files.
void BotWindow::apply() {
    storeDocKeep();
    std::error_code ec;
    if (!stdfs::exists(u8path(dir_), ec))  // the first change of this character: all files, so that others can take them
        for (FileText& f : files_) f.dirty = true;
    stdfs::create_directories(u8path(dir_), ec);
    bool ok = true;
    for (FileText& f : files_) {
        if (!f.dirty) continue;
        if (writeFile(u8path(dir_) / f.name, f.text)) {
            f.dirty = false;
        } else {
            ok = false;
            log::warn("bot: cannot write {}/{}", dir_, f.name);
            say(L("Cannot write ", "Не удалось записать ") + f.name, true);
        }
    }
    if (ok) say(L("Applied.", "Применено."));
    if (ok && send && core && core->state() == BotCore::State::Running) send("reload all");
}

void BotWindow::cancel() {
    const std::string doc = docName_;
    docName_.clear(), focus_.clear(), expanded_.clear(), menu_ = {};
    readAll();
    if (!doc.empty()) openDoc(doc);
    say(L("The changes are dropped.", "Изменения отменены."));
}

bool BotWindow::loadFrom(const std::string& folder) {
    const std::string doc = docName_;
    storeDocKeep();
    stdfs::path p = u8path(folder);
    std::error_code ec;
    if (stdfs::is_directory(p / "control", ec)) p /= "control";
    int n = 0;
    std::vector<FileText> next = files_;
    for (FileText& f : next) {
        std::string t;
        if (!readFile(p / f.name, t)) continue;
        if (f.name == "config.txt") {
            KoreConfig c;
            c.parse(t);
            for (const char* k : kPrivate)
                if (c.has(k) || config_.has(k)) c.set(k, config_.get(k));
            t = c.str();
        }
        f.text = std::move(t);
        f.dirty = true;
        ++n;
    }
    if (n == 0) {
        say(L("No bot settings in this folder.", "В этой папке нет настроек бота."), true);
        return false;
    }
    files_ = std::move(next);
    parseAll();
    docName_.clear();
    if (!doc.empty()) openDoc(doc);  // the editor shows the new text
    expanded_.clear();
    say(L("Loaded files: ", "Загружено файлов: ") + std::to_string(n) + L(". Press Apply to keep them.", ". Нажмите «Применить», чтобы оставить их."));
    return true;
}

bool BotWindow::saveTo(const std::string& folder) {
    storeDocKeep();
    stdfs::path p = u8path(folder);
    std::error_code ec;
    if (stdfs::is_directory(p / "control", ec)) p /= "control";
    int n = 0;
    for (const FileText& f : files_) {
        std::string t = f.text, theirs;
        if (f.name == "config.txt") {
            KoreConfig c, old;
            c.parse(t);
            KoreConfig def;
            std::size_t dn = 0;
            const KoreDefault* d = koreDefaults(dn);
            for (std::size_t i = 0; i < dn; ++i)
                if (f.name == d[i].name) def.parse(d[i].text);
            if (readFile(p / f.name, theirs)) old.parse(theirs);
            for (const char* k : kPrivate)
                if (c.has(k) || old.has(k)) c.set(k, old.has(k) ? old.get(k) : def.get(k));
            t = c.str();
        }
        if (writeFile(p / f.name, t)) ++n;
    }
    if (n < static_cast<int>(files_.size())) {
        say(L("Not every file could be written.", "Удалось записать не все файлы."), true);
        return false;
    }
    say(L("Saved files: ", "Сохранено файлов: ") + std::to_string(n));
    return true;
}

void BotWindow::folderPicked(const std::string& folder) {
    const int what = picking_;
    picking_ = 0;
    if (folder.empty() || what == 0) return;
    if (what == 1) loadFrom(folder);
    else saveTo(folder);
}

namespace {
// Every monster / item of the server once, in the order of the alphabet.
struct Named { std::string name, low; std::vector<std::string> ids; std::string note; int type = 0; };
void tidy(std::vector<Named>& v) {
    std::stable_sort(v.begin(), v.end(), [](const Named& a, const Named& b) { return a.low < b.low; });
    std::vector<Named> out;  // one name may belong to several numbers
    for (Named& n : v) {
        if (n.low.empty()) continue;
        if (!out.empty() && out.back().low == n.low) out.back().ids.push_back(n.ids[0]);
        else out.push_back(std::move(n));
    }
    v = std::move(out);
}
const std::vector<Named>& allMobs() {
    static const std::vector<Named> all = [] {
        std::vector<Named> v;
        std::size_t n = 0;
        const ref::Mob* m = ref::mobs(n);
        for (std::size_t i = 0; i < n; ++i) v.push_back({m[i].name, lower(m[i].name), {std::to_string(m[i].id)}, {}, 0});
        tidy(v);
        return v;
    }();
    return all;
}
const std::vector<Named>& allItems() {
    static const std::vector<Named> all = [] {
        std::vector<Named> v;
        std::size_t n = 0;
        const ref::Item* it = ref::items(n);
        for (std::size_t i = 0; i < n; ++i) {  // with the slots, as the bot names what is in the bag
            if (it[i].name[0] == '"') continue;  // "[Not For Sale] ...": never in the game
            const std::string s = std::string(it[i].name) + (it[i].slots > 0 ? " [" + std::to_string(it[i].slots) + "]" : "");
            v.push_back({s, lower(s), {std::to_string(it[i].id)}, it[i].effect, it[i].type});
        }
        tidy(v);
        return v;
    }();
    return all;
}
const Named* named(const std::vector<Named>& all, const std::string& name) {
    const std::string low = lower(name);
    const auto it = std::lower_bound(all.begin(), all.end(), low, [](const Named& a, const std::string& b) { return a.low < b; });
    return it != all.end() && it->low == low ? &*it : nullptr;
}
// The search goes by the name or by the beginning of the number; the number that fits ("" = none).
std::string fitId(const Named* m, const std::string& q) {
    if (m && !q.empty() && q.find_first_not_of("0123456789") == std::string::npos)
        for (const std::string& id : m->ids)
            if (id.starts_with(q)) return id;
    return {};
}
bool fits(const std::vector<Named>& all, const std::string& name, const std::string& q) {
    return contains(name, q) || !fitId(named(all, name), q).empty();
}
// "Poring (1002)" while a number is searched for, else the name alone.
std::string titled(const Named* m, const std::string& name, const std::string& q) {
    const std::string id = fitId(m, q);
    return id.empty() ? name : name + " (" + id + ")";
}
const std::vector<Named>& allSkills() {
    static const std::vector<Named> all = [] {
        std::vector<Named> v;
        std::size_t n = 0;
        const SkillRow* r = skillRows(n);
        for (std::size_t i = 0; i < n; ++i) v.push_back({r[i].kore, lower(r[i].kore), {std::to_string(r[i].id)}, {}, static_cast<int>(r[i].use)});
        tidy(v);
        return v;
    }();
    return all;
}
bool gear(int type) { return type == 4 || type == 5 || type == 8; }
bool usable(int type) { return type == 0 || type == 2 || type == 11 || type == 18; }
// For the search line of a list.
std::string searchKey(const Named& m) {
    std::string k = m.low + "\n" + lower(m.note);
    for (const std::string& id : m.ids) k += "\n#" + id;
    return k;
}
}  // namespace

// ---- small things ---------------------------------------------------------------------------------------------------

void BotWindow::goTo(int s) {
    storeDoc();
    section_ = std::clamp(s, 0, static_cast<int>(SectionN) - 1);
    tab_ = 0;
    scroll_ = 0;
    focus_.clear();
    menu_ = {};
    sectionSearch_.clear();
    if (section_ == Macros) openDoc("macros.txt");
    if (section_ == Files) openDoc("shop.txt");
}

// The words live here in English and Russian while S. shapes the window; they move to assets/texts for all languages
// once the interface is approved.
std::string BotWindow::L(const char* en, const char* ru) const {
    const bool r = h_ && (h_->lang == "ru" || h_->lang == "uk" || h_->lang == "be");
    return r ? ru : en;
}

void BotWindow::say(const std::string& s, bool bad) {
    status_ = s;
    statusBad_ = bad;
    statusAt_ = h_ ? h_->time : 0.0;
}

std::string BotWindow::clip(const std::string& s, float scale, float w) const {
    if (h_->font.width(s, scale) <= w) return s;
    usize lo = 0, hi = s.size();  // the longest start that fits, whole UTF-8 letters
    while (lo < hi) {
        const usize mid = (lo + hi + 1) / 2;
        if (h_->font.width(s.substr(0, mid), scale) <= w) lo = mid;
        else hi = mid - 1;
    }
    while (lo > 0 && lo < s.size() && (static_cast<unsigned char>(s[lo]) & 0xC0) == 0x80) --lo;
    return s.substr(0, lo);
}

void BotWindow::label(float x, float y, float w, const std::string& s, u32 c, float scale) {
    // a label a little too long shrinks, a much longer one is cut
    const float full = h_->font.width(s, scale);
    if (full > w) scale = std::max(scale * 0.8f, scale * w / full);
    h_->font.draw(h_->sb, x, y + (kRow - 8.0f * scale) * 0.5f, scale, c, clip(s, scale, w));
}

bool BotWindow::btn(float x, float y, float w, const std::string& s, bool enabled) {
    float scale = kText;
    const float tw = h_->font.width(s, scale);
    if (tw > w - 8.0f) scale *= (w - 8.0f) / tw;
    return ui::button(h_->sb, h_->font, in_, x, y, w, kRow, s, scale, enabled);
}

bool BotWindow::check(float x, float y, bool on) {
    const float s = 14.0f, by = y + (kRow - s) * 0.5f;
    ui::panel(h_->sb, x, by, s, s, col::kWinField);
    ui::border(h_->sb, x, by, s, s, on ? col::kAqua : rgba(0xA9, 0xAD, 0xB8, 230), 1.0f);
    if (on) ui::panel(h_->sb, x + 3.0f, by + 3.0f, s - 6.0f, s - 6.0f, col::kAqua);
    return in_.mousePressed && in_.hit(x - 4.0f, y, s + 8.0f, kRow);
}

// A text field over a value of a file: true each time the text changed. Longer than the box -> scrolled to the caret.
bool BotWindow::field(const std::string& id, float x, float y, float w, std::string& value, const std::string& hintText,
                      bool* enter) {
    const float fy = y + 2.0f, fh = kRow - 4.0f;
    const bool over = in_.hit(x, fy, w, fh);
    if (in_.mousePressed) {
        if (over && focus_ != id) {
            focus_ = id;
            edit_ = {};
            edit_.maxLen = 2000;
            edit_.value = value;
            edit_.caret = value.size();
        } else if (!over && focus_ == id) {
            focus_.clear();
        }
    }
    const bool foc = focus_ == id;
    static const ui::TextField box;
    box.draw(h_->sb, h_->font, x, fy, w, fh, false, 0.0);
    if (foc) ui::border(h_->sb, x, fy, w, fh, col::kAqua, 1.0f);
    const float ty = fy + (fh - 8.0f * kText) * 0.5f, room = w - 10.0f;
    if (!foc) {
        if (value.empty()) h_->font.draw(h_->sb, x + 5.0f, ty, kText, col::kWinTextDim, clip(hintText, kText, room));
        else h_->font.draw(h_->sb, x + 5.0f, ty, kText, col::kFieldText, clip(value, kText, room));
        return false;
    }
    usize from = 0;
    while (from < edit_.caret && h_->font.width(edit_.value.substr(from, edit_.caret - from), kText) > room) {
        ++from;
        while (from < edit_.value.size() && (static_cast<unsigned char>(edit_.value[from]) & 0xC0) == 0x80) ++from;
    }
    const float off = h_->font.width(edit_.value.substr(0, from), kText);
    edit_.hitFont = &h_->font;
    edit_.hitX = x + 5.0f - off, edit_.hitW = off + w;
    edit_.hitY = fy, edit_.hitH = fh, edit_.hitScale = kText;
    const std::string before = edit_.value;
    const bool ent = edit_.update(in_, true);
    h_->font.draw(h_->sb, x + 5.0f, ty, kText, col::kFieldText, clip(edit_.value.substr(std::min(from, edit_.value.size())), kText, room));
    if (std::fmod(h_->time, 1.0) < 0.5) {
        const usize a = std::min(from, edit_.caret);
        const float px = x + 5.0f + h_->font.width(edit_.value.substr(a, edit_.caret - a), kText);
        h_->sb.draw(std::min(px, x + w - 4.0f), ty - 1.0f, 1.5f, 10.0f, col::kFieldText);
    }
    if (ent) {
        if (enter) *enter = true;
        focus_.clear();
    }
    if (edit_.value == before) return false;
    value = edit_.value;
    return true;
}

void BotWindow::choice(const std::string& id, float x, float y, float w, const std::string& shown,
                       std::vector<std::string> labels, std::vector<std::string> values,
                       std::function<void(const std::string&)> pick) {
    const float fy = y + 2.0f, fh = kRow - 4.0f;
    static const ui::TextField box;
    box.draw(h_->sb, h_->font, x, fy, w, fh, false, 0.0);
    h_->font.draw(h_->sb, x + 5.0f, fy + (fh - 8.0f * kText) * 0.5f, kText, col::kFieldText, clip(shown, kText, w - 20.0f));
    for (int i = 0; i < 4; ++i)  // the arrow
        h_->sb.draw(x + w - 13.0f + static_cast<float>(i), fy + fh * 0.5f - 2.0f + static_cast<float>(i),
                    8.0f - 2.0f * static_cast<float>(i), 1.0f, col::kWinTextDim);
    if (in_.mousePressed && in_.hit(x, fy, w, fh)) {
        focus_.clear();
        menu_ = {id, x, fy + fh, w, std::move(labels), std::move(values), 0, true, std::move(pick)};
    }
}

void BotWindow::drawMenu(float bottom) {
    if (menu_.id.empty()) return;
    const InputState& in = h_->in;
    const float rh = 20.0f, top = menu_.find ? kRow + 2.0f : 0.0f;
    bool enter = in.keyEnter;
    if (menu_.find) {
        if (menu_.fresh) find_ = {}, find_.maxLen = 100;
        else enter = find_.update(in, true);
    }
    if (menu_.fresh || (menu_.find && menu_.asked != find_.value)) {
        if (!menu_.fresh) menu_.scroll = 0;
        menu_.asked = menu_.find ? find_.value : std::string();
        menu_.sel = -1;
        menu_.view.clear();
        const std::string q = lower(menu_.asked);
        const std::string id = !q.empty() && q.find_first_not_of("0123456789") == std::string::npos ? "#" + q : "";
        int title = -1;
        for (int k = 0; k < static_cast<int>(menu_.labels.size()); ++k) {
            const usize u = static_cast<usize>(k);
            if (menu_.values[u] == kMenuTitle) {
                title = k;
                if (q.empty()) menu_.view.push_back(k);
                continue;
            }
            if (!q.empty()) {
                const std::string& key = u < menu_.keys.size() && !menu_.keys[u].empty() ? menu_.keys[u] : menu_.labels[u];
                if (!contains(key, q) && (id.empty() || key.find(id) == std::string::npos)) continue;
                if (title >= 0) menu_.view.push_back(title), title = -1;
            }
            menu_.view.push_back(k);
        }
    }
    const int total = static_cast<int>(menu_.view.size());
    const int shown = std::min(total, 12);
    const auto isTitle = [&](int i) { return menu_.values[static_cast<usize>(menu_.view[static_cast<usize>(i)])] == kMenuTitle; };
    float w = menu_.w;
    if (!menu_.find)
        for (const std::string& s : menu_.labels) w = std::max(w, std::min(400.0f, h_->font.width(s, kText) + 22.0f));
    // a list with a search keeps its height while the search makes it shorter
    const int lines = menu_.find ? std::min(static_cast<int>(menu_.labels.size()), 12) : shown;
    const float hgt = top + rh * static_cast<float>(std::max(lines, 1)) + 4.0f;
    float y = menu_.y;
    if (y + hgt > bottom) y = std::max(4.0f, menu_.y - (kRow - 4.0f) - hgt);
    const float x = std::min(menu_.x, cx_ + cw_ - w);
    mx_ = x, my_ = y, mw_ = w, mh_ = hgt;
    const bool over = in.hit(x, y, w, hgt);
    if (in.wheel != 0.0f && (menu_.owner.empty() || over)) menu_.scroll -= static_cast<int>(in.wheel > 0 ? 3 : -3);
    if ((menu_.find || !menu_.owner.empty()) && !menu_.fresh && (in.keyUp || in.keyDown)) {
        const int step = in.keyDown ? 1 : -1;
        int k = menu_.sel + step;
        while (k >= 0 && k < total && isTitle(k)) k += step;
        if (k >= 0 && k < total) {
            menu_.sel = k;
            menu_.scroll = std::clamp(menu_.scroll, k - shown + 1, k);
        }
    }
    menu_.scroll = std::clamp(menu_.scroll, 0, std::max(0, total - shown));
    ui::panel(h_->sb, x, y, w, hgt, col::kWinBody);
    ui::border(h_->sb, x, y, w, hgt, col::kWinRing, 1.0f);
    if (menu_.find) {
        static const ui::TextField box;
        box.draw(h_->sb, h_->font, x + 3.0f, y + 3.0f, w - 6.0f, kRow - 4.0f, false, 0.0);
        const float ty = y + 3.0f + (kRow - 4.0f - 8.0f * kText) * 0.5f;
        if (find_.value.empty())
            h_->font.draw(h_->sb, x + 9.0f, ty, kText, col::kWinTextDim, clip(L("Search: name or ID", "Поиск: имя или ID"), kText, w - 18.0f));
        else h_->font.draw(h_->sb, x + 9.0f, ty, kText, col::kFieldText, clip(find_.value, kText, w - 18.0f));
        if (std::fmod(h_->time, 1.0) < 0.5)
            h_->sb.draw(std::min(x + 9.0f + h_->font.width(find_.value.substr(0, find_.caret), kText), x + w - 8.0f), ty - 1.0f, 1.5f, 10.0f, col::kFieldText);
        if (total == 0) h_->font.draw(h_->sb, x + 9.0f, y + top + 7.0f, kText, col::kWinTextDim, L("Nothing found.", "Ничего не найдено."));
    }
    int hit = -1;
    for (int i = 0; i < shown; ++i) {
        const int k = i + menu_.scroll;
        const float ry = y + top + 2.0f + rh * static_cast<float>(i);
        const bool title = isTitle(k);
        const bool hov = !title && in.hit(x, ry, w, rh);
        if (hov || k == menu_.sel) ui::panel(h_->sb, x + 1.0f, ry, w - 2.0f, rh, col::kWinSelect);
        if (hov) hit = k;
        h_->font.draw(h_->sb, x + 6.0f, ry + (rh - 8.0f * kText) * 0.5f, kText, title ? col::kWinAccent : col::kWinText,
                      clip(menu_.labels[static_cast<usize>(menu_.view[static_cast<usize>(k)])], kText, w - 14.0f));
    }
    if (total > shown) {
        const float room = hgt - top, th = std::max(14.0f, room * static_cast<float>(shown) / static_cast<float>(total));
        const float ty = y + top + (room - th) * static_cast<float>(menu_.scroll) / static_cast<float>(total - shown);
        ui::panel(h_->sb, x + w - 5.0f, ty, 4.0f, th, col::kWinRing);
    }
    if (menu_.fresh) {
        menu_.fresh = false;
        return;  // the click that opened it
    }
    int take = in.mousePressed ? hit : -1;
    if (take < 0 && enter && (menu_.find || !menu_.owner.empty())) {
        take = menu_.sel;
        if (take < 0 && menu_.find && !menu_.asked.empty())  // Enter after typing: the first that fits
            for (int k = 0; k < total && take < 0; ++k)
                if (!isTitle(k)) take = k;
    }
    if (take < 0 && (!in.mousePressed || over)) return;
    const Menu m = std::move(menu_);
    menu_ = {};
    if (take >= 0) m.pick(m.values[static_cast<usize>(m.view[static_cast<usize>(take)])]);
}

// The skills the character has now, grouped by what this kind of block does with them (S. 23.12): his own first, then
// those of the worn items, then the scrolls in the bag. A picked one brings its level, range and "cast on myself".
void BotWindow::skillMenu(const std::string& block, usize n, const std::string& key, float right, float y) {
    struct Group { const char *en, *ru; std::vector<SkillUse> uses; };
    using U = SkillUse;
    std::vector<Group> groups;
    if (block == "useSelf_skill") {
        groups = {{"On myself", "На себя", {U::Self}}, {"On myself and others", "На себя и других", {U::Friend}},
                  {"On the ground", "На землю", {U::GroundHelp}}};
    } else if (block == "partySkill") {
        groups = {{"On myself and others", "На себя и других", {U::Friend}}, {"Only on others", "Только на других", {U::Party}},
                  {"On the ground", "На землю", {U::GroundHelp}}};
    } else {
        groups = {{"On a target", "По цели", {U::Target}}, {"Combos", "Комбо", {U::Combo}},
                  {"On the ground", "По земле", {U::Ground}}, {"Around myself", "Вокруг себя", {U::Around}},
                  {"Weaken the target", "Ослабить цель", {U::Weaken}}, {"Traps", "Ловушки", {U::Trap}}};
        if (block == "attackComboSlot") std::swap(groups[0], groups[1]);
    }
    std::vector<Known> all = knownSkills ? knownSkills() : std::vector<Known>{};
    std::sort(all.begin(), all.end(), [](const Known& a, const Known& b) {
        const std::string x = lower(a.name), z = lower(b.name);
        return x != z ? x < z : a.level > b.level;
    });
    std::vector<std::string> labels, values, keys;
    const auto addGroup = [&](const std::string& title, const std::vector<SkillUse>& uses, int from) {
        bool first = true;
        for (usize i = 0; i < all.size(); ++i) {
            const Known& k = all[i];
            const SkillRow* r = skillRow(k.id);
            if (!r || (k.item.empty() ? 0 : k.amount == 0 ? 1 : 2) != from) continue;
            if (std::find(uses.begin(), uses.end(), r->use) == uses.end()) continue;
            if (first) labels.push_back(title), values.emplace_back(kMenuTitle);
            first = false;
            std::string s = "   " + k.name + "  " + L("lv ", "ур. ") + std::to_string(k.level);
            if (!k.item.empty()) s += "  (" + k.item + (k.amount > 0 ? ", " + std::to_string(k.amount) : "") + ")";
            labels.push_back(std::move(s)), values.push_back(std::to_string(i));
        }
    };
    std::vector<SkillUse> every;
    for (const Group& g : groups) {
        addGroup(L(g.en, g.ru), g.uses, 0);
        every.insert(every.end(), g.uses.begin(), g.uses.end());
    }
    addGroup(L("From worn items", "С надетых предметов"), every, 1);
    if (key.empty()) addGroup(L("Items in the bag", "Предметы в сумке"), every, 2);
    if (!labels.empty() || knownSkills) {  // the rest, for a skill still to be learned (S. 23.12)
        bool first = true;
        for (const Named& m : allSkills()) {
            if (key.empty() && std::find(every.begin(), every.end(), static_cast<SkillUse>(m.type)) == every.end()) continue;
            if (first) labels.push_back(L("All skills", "Все умения")), values.emplace_back(kMenuTitle);
            first = false;
            labels.push_back("   " + m.name), values.push_back("=" + m.name);
            keys.resize(labels.size());
            keys.back() = searchKey(m);
        }
    }
    if (labels.empty())
        labels.push_back(L("The character has no such skills", "У персонажа нет таких умений")), values.emplace_back(kMenuTitle);
    focus_.clear();
    menu_ = {block + "#skills", right - 300.0f, y + kRow - 2.0f, 300.0f, std::move(labels), std::move(values), 0, true,
             [this, block, n, key, all](const std::string& v) {
                 const std::vector<KoreConfig::Block> now = config_.blocks(block);
                 if (n >= now.size()) return;
                 if (v[0] == '=') {
                     if (key.empty()) config_.blockValue(now[n].open, v.substr(1));
                     else config_.blockSet(now[n].open, key, v.substr(1));
                     const Named* m = named(allSkills(), v.substr(1));
                     const bool mine = m && (m->type == static_cast<int>(SkillUse::Around) || m->type == static_cast<int>(SkillUse::Combo));
                     if (key.empty() && (block == "attackSkillSlot" || block == "attackComboSlot"))
                         if (mine || !config_.blockGet(now[n], "isSelfSkill").empty()) config_.blockSet(now[n].open, "isSelfSkill", mine ? "1" : "");
                     touch("config.txt");
                     return;
                 }
                 const Known& k = all[static_cast<usize>(std::stoi(v))];
                 const SkillRow* r = skillRow(k.id);
                 const int at = now[n].open;
                 if (!key.empty()) {
                     config_.blockSet(at, key, r->kore);
                     touch("config.txt");
                     return;
                 }
                 config_.blockValue(at, r->kore);
                 const auto has = [&](const char* o) {
                     const std::vector<std::string> sc = blockSchema(block);
                     return std::find(sc.begin(), sc.end(), o) != sc.end();
                 };
                 const auto set = [&](const char* o, const std::string& val) {
                     if (has(o) && (!val.empty() || !config_.blockGet(now[n], o).empty())) config_.blockSet(at, o, val);
                 };
                 const bool mine = r->use == SkillUse::Around;
                 set("lvl", std::to_string(k.level));
                 set("dist", !mine && k.range > 1 ? std::to_string(k.range) : "1.5");
                 if (block != "partySkill") set("isSelfSkill", mine || r->use == SkillUse::Combo ? "1" : "");
                 set("fromItem", k.amount > 0 ? k.itemKore : "");
                 touch("config.txt");
             }};
    menu_.find = true, menu_.keys = std::move(keys);
}

// The things the character has, those this field is about first (S. 23.12): potions by strength for healing, only what
// fits the place for equipment, potions and arrows first for buying.
void BotWindow::itemMenu(const std::string& id, For what, int wear, float right, float y, std::function<void(const std::string&)> pick) {
    struct Line { int group = 0, strength = 0; std::string name, text, note; bool cart = false; };
    enum { Hp, Both, Sp, Cure, Casts, Buff, Use, Ammo, Gear, Card, Other };
    static constexpr struct { const char *en, *ru; } kNames[] = {
        {"Restores HP", "Лечит HP"}, {"Restores HP and SP", "Лечит HP и SP"}, {"Restores SP", "Восстанавливает SP"},
        {"Removes ailments", "Снимает эффекты"}, {"Casts a skill", "Применяет умение"}, {"Strengthens", "Усиливает"},
        {"Other usable items", "Другие расходники"}, {"Arrows and bullets", "Стрелы и пули"}, {"Equipment", "Снаряжение"},
        {"Cards", "Карты"}, {"Other", "Прочее"}};
    std::vector<int> order = {Hp, Both, Sp, Cure, Casts, Buff, Use};
    if (what == For::HealSp) order = {Sp, Both, Hp, Cure, Casts, Buff, Use};
    if (what == For::Cast) order = {Casts};
    if (what == For::Stock) order = {Hp, Both, Sp, Ammo, Cure, Casts, Buff, Use, Other, Gear, Card};
    if (what == For::Any || what == For::InCart) order = {Other, Card, Gear, Hp, Both, Sp, Cure, Casts, Buff, Use, Ammo};
    if (wear != 0) order = {wear == 0x8000 ? Ammo : Gear};

    std::size_t n = 0;
    const ref::Item* db = ref::items(n);
    std::vector<Line> lines;
    for (const Have& h : haveItems ? haveItems() : std::vector<Have>{}) {
        if (h.cart ? wear != 0 || what == For::Cast : what == For::InCart) continue;
        const ref::Item* it = nullptr;
        for (std::size_t i = 0; i < n && !it; ++i)
            if (db[i].id == static_cast<std::uint32_t>(h.id)) it = &db[i];
        const int type = it ? it->type : 3;
        Line l;
        l.name = h.name, l.cart = h.cart;
        if (type == 10) l.group = Ammo;
        else if (type == 4 || type == 5 || type == 8) l.group = Gear;
        else if (type == 6) l.group = Card;
        else if (type != 0 && type != 2 && type != 11 && type != 18) l.group = Other;
        else {
            bool hp = false, sp = false, cure = false, casts = false, buff = false;
            std::istringstream ss(it->effect);  // "Restores 50-70 HP; Restores 10-12 SP"
            for (std::string e; std::getline(ss, e, ';');) {
                e.erase(0, e.find_first_not_of(' '));
                if (e.starts_with("Restores ")) {
                    const bool isSp = e.ends_with(" SP");
                    (isSp ? sp : hp) = true;
                    if (isSp == (what == For::HealSp) || l.strength == 0) {
                        l.strength = std::atoi(e.c_str() + 9);
                        if (e.find('%') != std::string::npos) l.strength *= 100;  // a share of the whole
                    }
                    l.note += (l.note.empty() ? "" : ", ") + e.substr(9);
                }
                cure |= e.starts_with("sc_end"), casts |= e.starts_with("Casts "), buff |= e.starts_with("Effect:");
            }
            l.group = casts ? Casts : hp && sp ? Both : hp ? Hp : sp ? Sp : cure ? Cure : buff ? Buff : Use;
        }
        if (wear != 0 && wear != 0x8000 && (h.wear & wear) == 0) continue;
        if (std::find(order.begin(), order.end(), l.group) == order.end()) continue;
        l.text = "   " + h.name + (h.amount > 1 ? "  x" + std::to_string(h.amount) : "") + (l.note.empty() ? "" : "  (" + l.note + ")") +
                 (h.cart && what != For::InCart ? L("  - in the cart", "  - в тележке") : "");
        lines.push_back(std::move(l));
    }
    std::sort(lines.begin(), lines.end(), [](const Line& a, const Line& b) {
        if (a.cart != b.cart) return b.cart;
        if (a.strength != b.strength) return a.strength > b.strength;
        return lower(a.name) < lower(b.name);
    });
    std::vector<std::string> labels, values;
    for (const int g : order) {
        bool first = true;
        for (const Line& l : lines) {
            if (l.group != g) continue;
            if (first) labels.push_back(L(kNames[g].en, kNames[g].ru)), values.emplace_back(kMenuTitle);
            first = false;
            labels.push_back(l.text), values.push_back(l.name);
        }
    }
    std::vector<std::string> keys;
    bool first = true;
    for (const Named& m : allItems()) {  // the rest, for a thing still to be found (S. 23.12)
        if (wear != 0 ? wear == 0x8000 ? m.type != 10 : !gear(m.type)
                      : (what == For::HealHp || what == For::HealSp) ? !usable(m.type) : what == For::Cast && !contains(m.note, "Casts "))
            continue;
        if (first) labels.push_back(L("All items", "Все предметы")), values.emplace_back(kMenuTitle);
        first = false;
        labels.push_back("   " + m.name), values.push_back(m.name);
        keys.resize(labels.size());
        keys.back() = searchKey({m.name, m.low, m.ids, {}, 0});
    }
    focus_.clear();
    menu_ = {id, right - 300.0f, y + kRow - 2.0f, 300.0f, std::move(labels), std::move(values), 0, true, std::move(pick)};
    menu_.find = true, menu_.keys = std::move(keys);
}

// ---- fields that hold names (S. 23.12: a list to pick from and names offered while typing) ---------------------------

namespace {
// Everything a kind of field can hold; `note` stands beside the name and is searched too.
const std::vector<Named>& allMaps() {
    static const std::vector<Named> all = [] {
        std::vector<Named> v;
        std::size_t n = 0;
        const MapRow* m = mapRows(n);
        for (std::size_t i = 0; i < n; ++i) v.push_back({m[i].map, lower(m[i].map), {}, m[i].title, 0});
        std::sort(v.begin(), v.end(), [](const Named& a, const Named& b) { return a.low < b.low; });
        return v;
    }();
    return all;
}
std::vector<Named> plain(const char* const* names, std::size_t n) {
    std::vector<Named> v;
    for (std::size_t i = 0; i < n; ++i) v.push_back({names[i], lower(names[i]), {}, {}, 0});
    return v;
}
// "prontera 146 89" of the Kafras / the shops
std::vector<Named> places(bool shops) {
    std::vector<Named> v;
    std::size_t n = 0;
    const ref::Npc* p = ref::npcs(n);
    for (std::size_t i = 0; i < n; ++i) {
        if (shops ? p[i].kind != 1 : p[i].kind == 1 || !contains(p[i].name, "Kafra")) continue;
        const std::string at = std::string(p[i].map) + " " + std::to_string(p[i].x) + " " + std::to_string(p[i].y);
        std::string note = p[i].name;
        for (const Named& m : allMaps())
            if (m.name == p[i].map && !m.note.empty()) note += ", " + m.note;
        v.push_back({at, lower(at), {}, note, 0});
    }
    std::sort(v.begin(), v.end(), [](const Named& a, const Named& b) { return a.low < b.low; });
    return v;
}
std::string noted(const Named& m) { return m.note.empty() ? m.name : m.name + "  (" + m.note + ")"; }
}  // namespace

// What the option or condition `key` holds ("target_monsters", "attackEquip_rightHand", "lockMap").
BotWindow::Holds BotWindow::holds(const std::string& key) {
    const std::string k = lower(key);
    const auto end = [&](const char* s) { return k.ends_with(s); };
    if (k == "storageauto_npc") return {Names::Kafra};
    if (k == "sellauto_npc" || k == "npc" || end("_npc")) return {Names::Shop};
    if (end("notmonsters") || k == "monsters" || end("_monsters")) return {Names::Monster, true};
    if (end("whenstatusactive") || end("whenstatusinactive")) return {Names::Status, true};
    if (end("inmap") || k == "allowedmaps") return {Names::Map, true};
    if (k == "lockmap" || k == "savemap" || end("death_map")) return {Names::Map};
    if (end("isjob") || end("isnotjob")) return {Names::Job, true};
    if (end("ininventory") || end("incart")) return {Names::Item, true, true};
    if (end("fromitem")) return {Names::Item};
    if (end("afterskill")) return {Names::Skill};
    if (k.starts_with("equip_") || k.starts_with("attackequip_") || k.find("_equip_") != std::string::npos)
        if (const int bits = wearBits(key)) return {Names::Gear, false, false, bits};
    return {};
}

// The value with one more name in it.
std::string BotWindow::join(const std::string& old, const std::string& name, const Holds& h) {
    const std::string add = h.count ? name + " > 0" : name;
    if (!h.many) return add;
    std::string s;
    std::istringstream ss(old);
    for (std::string one; std::getline(ss, one, ',');) {
        one.erase(0, one.find_first_not_of(' ') == std::string::npos ? one.size() : one.find_first_not_of(' '));
        while (!one.empty() && one.back() == ' ') one.pop_back();
        std::string bare = one.substr(0, h.count ? one.find_first_of("<>") : std::string::npos);
        while (!bare.empty() && bare.back() == ' ') bare.pop_back();
        if (lower(bare) == lower(name)) return old;
        if (!one.empty()) s += one + ", ";
    }
    return s + add;
}

// A field for names. The answer of its list comes with the next frame, so the caller writes it the same way as typed text.
bool BotWindow::nameField(const std::string& id, float x, float y, float w, std::string& value, const std::string& hintText,
                          const Holds& h, const std::string& key, bool button) {
    if (h.what == Names::None) return field(id, x, y, w, value, hintText);
    const float fw = button ? w - 68.0f : w;
    bool changed = false;
    if (picked_.id == id) {
        value = picked_.value;
        if (focus_ == id) edit_.value = value, edit_.caret = value.size();
        picked_ = {};
        changed = true;
    }
    if (field(id, x, y, fw, value, hintText)) {
        changed = true;
        offer(id, x, y, fw, h);
    }
    if (button && btn(x + w - 64.0f, y, 64.0f, L("List", "Список"))) {
        if (h.what == Names::Item || h.what == Names::Gear) {
            const bool cart = lower(key).ends_with("incart"), cast = lower(key).ends_with("fromitem");
            itemMenu(id + "#items", cart ? For::InCart : cast ? For::Cast : For::Any, h.wear, x + w, y,
                     [this, id, h, value](const std::string& s) { picked_ = {id, join(value, s, h)}; });
        } else {
            nameMenu(id, h, value, x + w, y);
        }
    }
    return changed;
}

// The names that fit what is being typed, under the field: those that begin so first.
void BotWindow::offer(const std::string& id, float x, float y, float w, const Holds& h) {
    menu_ = {};
    const std::string& all = edit_.value;
    usize from = 0, to = all.size();
    if (h.many) {
        const usize c = std::min(edit_.caret, all.size());
        if (const usize p = c > 0 ? all.rfind(',', c - 1) : std::string::npos; p != std::string::npos) from = p + 1;
        to = std::min(all.find(',', c), all.size());
    }
    const usize sign = h.count ? all.find_first_of("<>", from) : std::string::npos;
    const bool amount = sign < to;
    to = std::min(to, sign);
    while (from < to && all[from] == ' ') ++from;
    usize last = to;
    while (last > from && all[last - 1] == ' ') --last;
    const std::string q = lower(all.substr(from, last - from));
    if (q.empty()) return;

    std::vector<std::string> labels[2], values[2];
    const auto look = [&](const Named& m, bool mine = false) {
        const std::string fit = fitId(&m, q);
        const bool begins = m.low.starts_with(q) || !fit.empty() || (mine && m.low.find(q) != std::string::npos);
        if (!begins && m.low.find(q) == std::string::npos && !contains(m.note, q)) return;
        const int g = begins ? 0 : 1;
        if (labels[g].size() >= 60) return;
        labels[g].push_back(fit.empty() ? h.what == Names::Item || h.what == Names::Gear ? m.name : noted(m) : m.name + " (" + fit + ")");
        values[g].push_back(m.name);
    };
    const auto lookAll = [&](const std::vector<Named>& v) {
        for (const Named& m : v) look(m);
    };
    switch (h.what) {
        case Names::Monster: lookAll(allMobs()); break;
        case Names::Skill: lookAll(allSkills()); break;
        case Names::Map: lookAll(allMaps()); break;
        case Names::Item:
        case Names::Gear: {
            std::vector<std::string> own;  // "+7 Katana [Hydra*2] [4]" of the bag goes before the bare name
            for (const Have& b : haveItems ? haveItems() : std::vector<Have>{})
                if (b.wear != 0 && (h.wear == 0 || (b.wear & h.wear) != 0) && std::find(own.begin(), own.end(), b.name) == own.end()) {
                    own.push_back(b.name);
                    look({b.name, lower(b.name), {}, {}, 0}, true);
                }
            for (const Named& m : allItems())
                if ((!h.use || usable(m.type)) && (h.wear == 0 || (h.wear == 0x8000 ? m.type == 10 : gear(m.type))) && std::find(own.begin(), own.end(), m.name) == own.end())
                    if (m.low.find(q) != std::string::npos || !fitId(&m, q).empty()) look(m);
            break;
        }
        case Names::Status: {
            std::size_t n = 0;
            const char* const* p = statusNames(n);
            lookAll(plain(p, n));
            break;
        }
        case Names::Job: {
            std::size_t n = 0;
            const char* const* p = jobNames(n);
            lookAll(plain(p, n));
            break;
        }
        case Names::Kafra: lookAll(places(false)); break;
        case Names::Shop: lookAll(places(true)); break;
        case Names::None: break;
    }
    labels[0].insert(labels[0].end(), labels[1].begin(), labels[1].end());
    values[0].insert(values[0].end(), values[1].begin(), values[1].end());
    if (values[0].empty() || (values[0].size() == 1 && lower(values[0][0]) == q)) return;
    menu_.id = id + "#offer", menu_.owner = id;
    menu_.x = x, menu_.y = y + kRow - 2.0f, menu_.w = std::max(200.0f, std::min(w, 300.0f));
    menu_.labels = std::move(labels[0]), menu_.values = std::move(values[0]);
    menu_.fresh = true;
    menu_.pick = [this, id, all, from, last, h, amount](const std::string& s) {
        std::string tail = all.substr(last);
        if (h.count && !amount) tail = " > 0" + tail;
        picked_ = {id, all.substr(0, from) + s + tail};
    };
}

// The whole list with a search.
void BotWindow::nameMenu(const std::string& id, const Holds& h, const std::string& now, float right, float y) {
    std::vector<Named> made;
    const std::vector<Named>* v = &made;
    std::size_t n = 0;
    switch (h.what) {
        case Names::Monster: v = &allMobs(); break;
        case Names::Skill: v = &allSkills(); break;
        case Names::Map: v = &allMaps(); break;
        case Names::Status: { const char* const* p = statusNames(n); made = plain(p, n); break; }
        case Names::Job: { const char* const* p = jobNames(n); made = plain(p, n); break; }
        case Names::Kafra: made = places(false); break;
        case Names::Shop: made = places(true); break;
        default: return;
    }
    focus_.clear();
    menu_ = {};
    menu_.id = id + "#names", menu_.x = right - 300.0f, menu_.y = y + kRow - 2.0f, menu_.w = 300.0f;
    for (const Named& m : *v) menu_.labels.push_back(noted(m)), menu_.values.push_back(m.name), menu_.keys.push_back(searchKey(m));
    menu_.fresh = menu_.find = true;
    menu_.pick = [this, id, h, now](const std::string& s) { picked_ = {id, join(now, s, h)}; };
}

// ---- the scrolled rows ----------------------------------------------------------------------------------------------

template <class F>
void BotWindow::row(F&& f) {
    const int i = rowN_++ - scroll_;
    if (i < 0 || kRow * static_cast<float>(i + 1) > ch_ + 0.5f) return;
    f(cy_ + kRow * static_cast<float>(i));
}

// A row above the list that does not scroll: the head of a table, its common rule.
template <class F>
void BotWindow::pinned(F&& f) {
    f(cy_);
    cy_ += kRow;
    ch_ -= kRow;
}

void BotWindow::endRows() {
    const int vis = std::max(1, static_cast<int>((ch_ + 0.5f) / kRow));
    const int maxS = std::max(0, rowN_ - vis);
    if (in_.wheel != 0.0f && in_.hit(cx_, cy_, cw_, ch_)) scroll_ -= static_cast<int>(in_.wheel > 0 ? 3 : -3);
    if (maxS > 0) {
        const float tx = cx_ + cw_ - 8.0f, th = std::max(20.0f, ch_ * static_cast<float>(vis) / static_cast<float>(rowN_));
        auto thumb = [&] { return cy_ + (ch_ - th) * static_cast<float>(std::clamp(scroll_, 0, maxS)) / static_cast<float>(maxS); };
        const float my = static_cast<float>(in_.mouseY);
        if (!in_.mouseDown) sbDrag_ = false;
        if (in_.mousePressed && in_.hit(tx - 2.0f, cy_, 12.0f, ch_)) {
            sbDrag_ = true;
            sbGrab_ = my >= thumb() && my < thumb() + th ? my - thumb() : th * 0.5f;
        }
        if (sbDrag_) scroll_ = static_cast<int>(std::lround(std::clamp((my - sbGrab_ - cy_) / std::max(1.0f, ch_ - th), 0.0f, 1.0f) * static_cast<float>(maxS)));
        ui::panel(h_->sb, tx, cy_, 7.0f, ch_, rgba(0, 0, 0, 30));
        ui::panel(h_->sb, tx, thumb(), 7.0f, th, rgba(0x82, 0x94, 0xC8, 220));
    }
    scroll_ = std::clamp(scroll_, 0, maxS);
    rowN_ = 0;
}

void BotWindow::header(const std::string& s) {
    row([&](float y) {
        label(cx_ + 2.0f, y + 2.0f, cw_ - 20.0f, s, col::kWinAccent, 1.0f);
        h_->sb.draw(cx_, y + kRow - 2.0f, cw_ - 14.0f, 1.0f, col::kWinBorder);
    });
}

void BotWindow::hint(const std::string& s) {
    row([&](float y) { label(cx_ + 2.0f, y, cw_ - 18.0f, s, col::kWinTextDim, 0.9f); });
}

// One known option of config.txt.
void BotWindow::option(int def) {
    const OptionDef& d = kOptions[def];
    row([&](float y) {
        const std::string key = d.key, v = config_.get(key);
        const float vx = cx_ + 330.0f;
        const bool known = d.type != 'c' && d.type != 'b' ? true : false;
        if (in_.hit(cx_, y, cw_ - 12.0f, kRow)) {
            ui::panel(h_->sb, cx_, y, cw_ - 12.0f, kRow, col::kWinRowHover);
            hoverKey_ = key + (v.empty() ? "" : " " + v);
        }
        label(cx_ + 4.0f, y, 318.0f, L(d.en, d.ru), col::kWinText);
        if (d.type == 'b' && (v.empty() || v == "0" || v == "1")) {
            if (check(vx, y, v == "1")) setOpt(key, v == "1" ? "0" : "1");
            return;
        }
        if (d.type == 'c') {
            std::vector<std::string> labels, values;
            std::string shown = v;
            std::istringstream ss(L(d.optsEn, d.optsRu));  // "0=never|1=..."
            for (std::string o; std::getline(ss, o, '|');) {
                const usize eq = o.find('=');
                values.push_back(o.substr(0, eq));
                labels.push_back(o.substr(eq + 1));
                if (values.back() == v || (v.empty() && values.back() == "0")) shown = labels.back();
            }
            choice(key, vx, y, 230.0f, shown, labels, values, [this, key](const std::string& nv) { setOpt(key, nv); });
            return;
        }
        std::string nv = v;
        const float w = d.type == 'n' ? 80.0f : cw_ - 330.0f - 16.0f;
        if (nameField(key, vx, y, w, nv, "", d.type == 't' ? holds(key) : Holds{}, key)) setOpt(key, d.type == 'n' ? word(nv) : nv);
        if (known && *d.unitEn) label(vx + w + 6.0f, y, 150.0f, L(d.unitEn, d.unitRu), col::kWinTextDim);
    });
}

void BotWindow::optionsOf(int section, int tab) {
    for (int i = 0; i < kOptionN; ++i) {
        if (kOptions[i].section != section || kOptions[i].tab != tab) continue;
        if (kOptions[i].type == 'h') header(L(kOptions[i].en, kOptions[i].ru));
        else option(i);
    }
}

// The blocks of one kind ("attackSkillSlot Bash { ... }"): a line each, opened by its arrow.
void BotWindow::blocksOf(const std::string& name, const std::string& title, const std::string& valueHint) {
    const std::vector<KoreConfig::Block> all = config_.blocks(name);
    header(title);
    int remove = -1, move = -1, dir = 0;
    const bool skill = name == "attackSkillSlot" || name == "useSelf_skill" || name == "partySkill" || name == "attackComboSlot";
    const bool heal = name == "useSelf_item", things = heal || name == "buyAuto" || name == "getAuto";
    for (usize n = 0; n < all.size(); ++n) {
        const KoreConfig::Block& b = all[n];
        const std::string id = name + "#" + std::to_string(n);
        bool& exp = expanded_[id];
        row([&](float y) {
            const bool off = config_.blockGet(b, "disabled") == "1";
            if (check(cx_ + 4.0f, y, !off)) {
                config_.blockSet(b.open, "disabled", off ? "0" : "1");
                touch("config.txt");
            }
            if (btn(cx_ + 26.0f, y, 22.0f, exp ? "-" : "+")) exp = !exp;
            std::string v = b.value;
            const float bx = cx_ + cw_ - 14.0f, lw = skill || things ? 68.0f : 0.0f;
            // its list knows more than names (levels, what heals), so the button is its own
            const Holds what = skill ? Holds{Names::Skill} : things ? Holds{Names::Item, heal, false, 0, heal} : Holds{};
            if (nameField(id, cx_ + 54.0f, y, cw_ - 54.0f - 104.0f - lw, v, valueHint, what, "", false)) {
                config_.blockValue(b.open, v);
                touch("config.txt");
            }
            if (skill && btn(bx - 150.0f, y, 64.0f, L("List", "Список"))) skillMenu(name, n, "", bx - 86.0f, y);
            if (things && btn(bx - 150.0f, y, 64.0f, L("List", "Список"))) {
                const bool sp = !config_.blockGet(b, "sp").empty() && config_.blockGet(b, "hp").empty();
                itemMenu(id + "#items", !heal ? For::Stock : sp ? For::HealSp : For::HealHp, 0, bx - 86.0f, y,
                         [this, name, n, heal](const std::string& s) {
                             const std::vector<KoreConfig::Block> now = config_.blocks(name);
                             if (n >= now.size()) return;
                             std::string names;  // healing takes several names: the first one in the bag is used
                             std::istringstream ss(heal ? now[n].value : "");
                             for (std::string one; std::getline(ss, one, ',');) {
                                 one.erase(0, one.find_first_not_of(' '));
                                 if (lower(one) == lower(s)) return;
                                 if (!one.empty()) names += one + ", ";
                             }
                             config_.blockValue(now[n].open, names + s);
                             touch("config.txt");
                         });
            }
            if (btn(bx - 80.0f, y, 24.0f, "\xE2\x96\xB2", n > 0)) move = b.open, dir = -1;
            if (btn(bx - 54.0f, y, 24.0f, "\xE2\x96\xBC", n + 1 < all.size())) move = b.open, dir = 1;
            if (btn(bx - 28.0f, y, 24.0f, "x")) remove = b.open;
        });
        if (!exp) continue;
        const std::vector<std::string> schema = blockSchema(name);
        std::vector<std::string> have, freeKeys, freeLabels;
        for (const KoreConfig::Option& o : config_.blockOptions(b))
            if (o.key != "disabled" && std::find(have.begin(), have.end(), o.key) == have.end()) have.push_back(o.key);
        for (const std::string& k : schema)
            if (std::find(have.begin(), have.end(), k) == have.end() && k != "disabled")
                freeKeys.push_back(k), freeLabels.push_back(L(conditionEn(k), conditionRu(k)) + "  (" + k + ")");
        for (const std::string& k : have)
            row([&](float y) {
                const std::string v0 = config_.blockGet(b, k);
                std::string v = v0;
                if (in_.hit(cx_, y, cw_ - 12.0f, kRow)) hoverKey_ = k + (v0.empty() ? "" : " " + v0);
                label(cx_ + 56.0f, y, 236.0f, L(conditionEn(k), conditionRu(k)), v0.empty() ? col::kWinTextDim : col::kWinText);
                Holds what = holds(k);
                if (name == "equipAuto" && wearBits(k) != 0) what = {Names::Gear, false, false, wearBits(k)};
                const bool mine = k == "afterSkill";  // the character's skills first
                if (nameField(id + "." + k, cx_ + 300.0f, y, cw_ - 300.0f - 18.0f - (mine ? 68.0f : 0.0f), v, conditionHint(k), what, k, !mine)) {
                    config_.blockSet(b.open, k, v);
                    touch("config.txt");
                }
                if (mine && btn(cx_ + cw_ - 82.0f, y, 64.0f, L("List", "Список"))) skillMenu(name, n, k, cx_ + cw_ - 18.0f, y);
            });
        row([&](float y) {
            choice(id + "+", cx_ + 56.0f, y, 236.0f, L("Add a condition...", "Добавить условие..."), freeLabels, freeKeys,
                   [this, name, n, id](const std::string& k) {
                       const std::vector<KoreConfig::Block> now = config_.blocks(name);
                       if (n >= now.size()) return;
                       config_.blockSet(now[n].open, k, blockDefault(k));
                       touch("config.txt");
                   });
        });
    }
    row([&](float y) {
        const auto add = [&](const std::vector<std::pair<std::string, std::string>>& begin) {
            const int at = config_.blockAdd(name, "");
            for (const auto& [k, v] : begin) config_.blockSet(at, k, v);
            expanded_[name + "#" + std::to_string(all.size())] = true;
            touch("config.txt");
        };
        if (!heal) {
            if (btn(cx_ + 4.0f, y, 150.0f, L("+ Add", "+ Добавить"))) add(blockStart(name));
            return;
        }
        if (btn(cx_ + 4.0f, y, 150.0f, L("+ Restore HP", "+ Лечить HP"))) add(blockStart(name));
        if (btn(cx_ + 160.0f, y, 150.0f, L("+ Restore SP", "+ Восстановить SP"))) add({{"sp", "< 30%"}, {"notInTown", "1"}});
        if (btn(cx_ + 316.0f, y, 150.0f, L("+ Other", "+ Другое"))) add({{"timeout", "60"}, {"notInTown", "1"}});
    });
    if (remove >= 0) {
        config_.blockRemove(remove);
        for (usize n = 0; n <= all.size(); ++n) expanded_.erase(name + "#" + std::to_string(n));
        focus_.clear();
        touch("config.txt");
    } else if (move >= 0) {
        config_.blockMove(move, dir);
        for (usize n = 0; n < all.size(); ++n)
            if (all[n].open == move) {
                const usize m = dir < 0 ? n - 1 : n + 1;
                std::swap(expanded_[name + "#" + std::to_string(n)], expanded_[name + "#" + std::to_string(m)]);
            }
        focus_.clear();
        touch("config.txt");
    }
}

void BotWindow::tabs(const std::vector<std::string>& names) {
    float x = cx_;
    for (usize i = 0; i < names.size(); ++i) {
        const float w = h_->font.width(names[i], kText) + 20.0f;
        const bool sel = static_cast<int>(i) == tab_;
        ui::panel(h_->sb, x, cy_, w, kRow - 2.0f, sel ? col::kWinSelect : col::kWinContent);
        ui::border(h_->sb, x, cy_, w, kRow - 2.0f, sel ? col::kAqua : col::kWinBorder, 1.0f);
        h_->font.draw(h_->sb, x + 10.0f, cy_ + 7.0f, kText, col::kWinText, names[i]);
        if (in_.mousePressed && in_.hit(x, cy_, w, kRow - 2.0f) && !sel) {
            tab_ = static_cast<int>(i);
            scroll_ = 0;
            focus_.clear();
            sectionSearch_.clear();
        }
        x += w + 4.0f;
    }
    cy_ += kRow + 4.0f;
    ch_ -= kRow + 4.0f;
}

void BotWindow::searchBox(const std::string& hintText) {
    if (field("search", cx_, cy_, 300.0f, sectionSearch_, hintText)) scroll_ = 0;
    cy_ += kRow + 4.0f;
    ch_ -= kRow + 4.0f;
}

// ---- the sections ---------------------------------------------------------------------------------------------------

namespace {
// Those that the search shows and that have no row of their own yet.
std::vector<const Named*> others(const std::vector<Named>& all, const std::string& q, const KoreTable& have) {
    std::set<std::string> own;
    for (const KoreTable::Row& r : have.rows()) own.insert(lower(r.name));
    std::vector<const Named*> out;
    const std::string low = lower(q);
    for (const Named& m : all)
        if ((m.low.find(low) != std::string::npos || !fitId(&m, q).empty()) && !own.contains(m.low)) out.push_back(&m);
    return out;
}
// The rows of a table as the window lists them: "all" first, then by the alphabet.
std::vector<KoreTable::Row> sorted(std::vector<KoreTable::Row> v) {
    std::stable_sort(v.begin(), v.end(), [](const KoreTable::Row& a, const KoreTable::Row& b) {
        const std::string x = lower(a.name), y = lower(b.name);
        return (x == "all") != (y == "all") ? x == "all" : x < y;
    });
    return v;
}
// Homunculi (6001 - 6016, homunculus_db.txt) and mercenaries (6017 - 6046, mercenary_db.txt) of the players walk about
// as monsters; the bot leaves them alone. What this server has not got (6047 and up) is a homunculus elsewhere.
const char* companion(const std::string& id) {
    static constexpr const char* kHomun[4] = {"Lif", "Amistr", "Filir", "Vanilmirth"};
    static constexpr const char* kMerc[30] = {
        "Mina",  "Dororu", "Nami",   "Elfin", "Clara",   "Dali",  "Karaya", "Hiyori", "Kero",     "Sukye",
        "David", "Ellen",  "Luise",  "Frank", "Ryan",    "Paolo", "Jens",   "Thierry", "Steven",  "Wayne",
        "Rodin", "Lancer", "Nathan", "Roan",  "Orizaro", "Thyla", "Ben",    "Pinaka", "Kuhlmann", "Roux"};
    if (id.size() != 4 || id.compare(0, 2, "60") != 0 || !number(id)) return nullptr;
    const int n = std::stoi(id) - 6001;
    return n < 0 ? nullptr : n < 16 ? kHomun[n % 4] : n < 46 ? kMerc[n - 16] : "Homunculus";
}
// A monster may be written by its number: its name beside it.
std::string mobTitle(const std::string& name) {
    if (!number(name)) return name;
    if (const char* c = companion(name)) return std::string(c) + " (" + name + ")";
    std::size_t n = 0;
    const ref::Mob* m = ref::mobs(n);
    for (std::size_t i = 0; i < n; ++i)
        if (std::to_string(m[i].id) == name) return std::string(m[i].name) + " (" + name + ")";
    return name;
}
}  // namespace

void BotWindow::drawMonsters() {
    // The rule "all" of the bot counts for every monster without a row of its own.
    const auto common = [](const KoreTable::Row& r) { return lower(r.name) == "all"; };
    const std::vector<KoreTable::Row> rows = mons_.rows();
    const bool own = std::any_of(rows.begin(), rows.end(), [&](const KoreTable::Row& r) { return !common(r) && !companion(r.name); });
    if (check(cx_ + 504.0f, cy_, ownOnly_)) ownOnly_ = !ownOnly_, scroll_ = 0;
    label(cx_ + 526.0f, cy_, 88.0f, L("Own rules", "Свои правила"), col::kWinText);
    if (btn(cx_ + 308.0f, cy_, 188.0f, L("Apply the rule to everyone", "Применить правило ко всем"), own)) {
        for (const KoreTable::Row& r : rows)
            if (!common(r) && !companion(r.name)) mons_.remove(r.name);
        touch("mon_control.txt");
        focus_.clear();
        say(L("Every monster follows the common rule now.", "Теперь все монстры подчиняются общему правилу."));
        return;
    }
    searchBox(L("Find a monster: name or ID", "Найти монстра: имя или ID"));
    const std::vector<std::string> av = {"-1", "0", "1", "2", "3"};
    const std::vector<std::string> al = {L("leave alone always", "не трогать никогда"), L("only answer", "только отвечать"),
                                         L("attack", "атаковать"), L("attack even from sitting", "атаковать, даже если сидит"),
                                         L("hit once (lure)", "ударить раз (собирать)")};
    const std::vector<std::string> tv = {"0", "1", "2", "3"};
    const std::vector<std::string> tl = {L("no", "нет"), L("on sight", "если видит"), L("if it attacks", "если атакует"),
                                         L("disconnect on sight", "увидел: выйти из игры")};
    const float xa = cx_ + 180.0f, xt = cx_ + 350.0f, xl = cx_ + 500.0f;
    std::string removed;
    const auto line = [&](float y, const std::string& name, const std::string& title, const std::vector<std::string>& args, u32 color, bool canRemove) {
        if (in_.hit(cx_, y, cw_ - 12.0f, kRow)) ui::panel(h_->sb, cx_, y, cw_ - 12.0f, kRow, col::kWinRowHover);
        label(cx_ + 4.0f, y, 170.0f, title, color);
        auto shown = [](const std::string& v, const std::vector<std::string>& vals, const std::vector<std::string>& labs) {
            for (usize i = 0; i < vals.size(); ++i)
                if (vals[i] == v) return labs[i];
            return v;
        };
        const auto put = [this, name, args](usize i, const std::string& v) {
            mons_.set(name, withArg(args.empty() ? std::vector<std::string>{"1", "0", "0"} : args, i, v));
            touch("mon_control.txt");
        };
        choice("ma" + name, xa, y, 164.0f, shown(arg(args, 0, "1"), av, al), al, av, [put](const std::string& v) { put(0, v); });
        choice("mt" + name, xt, y, 144.0f, shown(arg(args, 1, "0"), tv, tl), tl, tv, [put](const std::string& v) { put(1, v); });
        std::string lv = arg(args, 4, "");
        if (lv == "0") lv.clear();
        if (field("ml" + name, xl, y, 46.0f, lv)) {
            lv = word(lv);
            if (lv.empty() || number(lv)) put(4, lv);
        }
        if (canRemove && btn(cx_ + cw_ - 38.0f, y, 24.0f, "x")) removed = name;
    };
    const KoreTable::Row* all = mons_.find("all");
    const std::vector<std::string> allArgs = all ? all->args : std::vector<std::string>{"1", "0", "0"};
    pinned([&](float y) {
        label(cx_ + 4.0f, y, 170.0f, L("Monster", "Монстр"), col::kWinAccent);
        label(xa, y, 160.0f, L("What to do", "Что делать"), col::kWinAccent);
        label(xt, y, 140.0f, L("Teleport away", "Телепортироваться"), col::kWinAccent);
        label(xl, y, 60.0f, L("From lv", "С уровня"), col::kWinAccent);
    });
    pinned([&](float y) { line(y, "all", L("All monsters", "Все монстры"), allArgs, col::kWinAccent, false); });
    // One list by the alphabet, so that a monster stays where it is when it gets a rule of its own; the dim ones follow
    // the common rule. Homunculi and mercenaries at the end.
    struct Entry { std::string title, key; const KoreTable::Row* own; const Named* mob = nullptr; };
    std::vector<Entry> list, pets;
    for (const KoreTable::Row& r : rows) {
        if (common(r)) continue;
        const std::string title = mobTitle(r.name);
        if (fits(allMobs(), title, sectionSearch_))
            (companion(r.name) ? pets : list).push_back({titled(named(allMobs(), title), title, sectionSearch_), lower(title), &r});
    }
    if (!ownOnly_)
        for (const Named* m : others(allMobs(), sectionSearch_, mons_)) list.push_back({titled(m, m->name, sectionSearch_), m->low, nullptr, m});
    for (std::vector<Entry>* v : {&list, &pets})
        std::stable_sort(v->begin(), v->end(), [](const Entry& a, const Entry& b) { return a.key < b.key; });
    const auto show = [&](const Entry& e) {
        row([&](float y) {
            line(y, e.own ? e.own->name : e.mob->name, e.title, e.own ? e.own->args : allArgs, e.own ? col::kWinText : col::kWinTextDim, e.own != nullptr);
        });
    };
    for (const Entry& e : list) show(e);
    if (!pets.empty()) header(L("Homunculi and mercenaries of the players", "Гомункулы и наёмники игроков"));
    for (const Entry& e : pets) show(e);
    if (!removed.empty()) {
        mons_.remove(removed);
        touch("mon_control.txt");
    }
}

void BotWindow::drawPriority() {
    searchBox(L("Find or add a monster: name or ID", "Найти или добавить: имя или ID"));
    hint(L("The bot attacks the upper ones first.", "Бот сначала атакует тех, кто выше."));
    std::string removed, moved;
    int dir = 0;
    const std::vector<KoreTable::Row> rows = prio_.rows();
    for (usize i = 0; i < rows.size(); ++i) {
        const std::string& n = rows[i].name;
        row([&](float y) {
            label(cx_ + 4.0f, y, 300.0f, std::to_string(i + 1) + ".  " + n, col::kWinText);
            if (btn(cx_ + 320.0f, y, 24.0f, "\xE2\x96\xB2", i > 0)) moved = n, dir = -1;
            if (btn(cx_ + 348.0f, y, 24.0f, "\xE2\x96\xBC", i + 1 < rows.size())) moved = n, dir = 1;
            if (btn(cx_ + 376.0f, y, 24.0f, "x")) removed = n;
        });
    }
    if (!removed.empty()) prio_.remove(removed), touch("priority.txt");
    if (!moved.empty()) prio_.move(moved, dir), touch("priority.txt");
    header(L("Add from the list of monsters", "Добавить из списка монстров"));
    for (const Named* m : others(allMobs(), sectionSearch_, prio_))
        row([&](float y) {
            if (btn(cx_ + 4.0f, y, 24.0f, "+")) prio_.set(m->name, {}), touch("priority.txt");
            label(cx_ + 36.0f, y, 300.0f, titled(m, m->name, sectionSearch_), col::kWinText);
        });
}

void BotWindow::drawPickup() {
    if (btn(cx_ + 308.0f, cy_, 110.0f, L("From the bag", "Из сумки")))
        itemMenu("pickup#items", For::Any, 0, cx_ + 418.0f, cy_, [this](const std::string& s) {
            if (!pickup_.find(s)) pickup_.set(s, {"1"}), touch("pickupitems.txt");
        });
    searchBox(L("Find or add an item: name or ID", "Найти или добавить: имя или ID"));
    const std::vector<std::string> v = {"-1", "0", "1", "2"};
    const std::vector<std::string> l = {L("drop it from the bag", "выбрасывать из сумки"), L("leave it", "не поднимать"),
                                        L("pick up", "поднимать"), L("pick up first of all", "поднимать в первую очередь")};
    std::string removed;
    const std::vector<KoreTable::Row> rows = sorted(pickup_.rows());
    for (const KoreTable::Row& r : rows) {
        const bool all = lower(r.name) == "all";
        if (!all && !fits(allItems(), r.name, sectionSearch_)) continue;
        row([&](float y) {
            label(cx_ + 4.0f, y, 270.0f, all ? L("All other items", "Все остальные предметы") : titled(named(allItems(), r.name), r.name, sectionSearch_), col::kWinText);
            const std::string a = arg(r.args, 0, "1");
            std::string shown = a;
            for (usize i = 0; i < v.size(); ++i)
                if (v[i] == a) shown = l[i];
            choice("p" + r.name, cx_ + 290.0f, y, 210.0f, shown, l, v, [this, r](const std::string& nv) {
                pickup_.set(r.name, {nv});
                touch("pickupitems.txt");
            });
            if (!all && btn(cx_ + cw_ - 38.0f, y, 24.0f, "x")) removed = r.name;
        });
    }
    if (!removed.empty()) pickup_.remove(removed), touch("pickupitems.txt");
    if (sectionSearch_.size() < 2) return;
    header(L("Add from the list of items", "Добавить из списка предметов"));
    for (const Named* m : others(allItems(), sectionSearch_, pickup_))
        row([&](float y) {
            if (btn(cx_ + 4.0f, y, 24.0f, "+")) pickup_.set(m->name, {"0"}), touch("pickupitems.txt");
            label(cx_ + 36.0f, y, 300.0f, titled(m, m->name, sectionSearch_), col::kWinText);
        });
}

void BotWindow::drawItemRules() {
    if (btn(cx_ + 308.0f, cy_, 110.0f, L("From the bag", "Из сумки")))
        itemMenu("rules#items", For::Any, 0, cx_ + 418.0f, cy_, [this](const std::string& s) {
            if (!items_.find(s)) items_.set(s, {"0", "1", "0"}), touch("items_control.txt");
        });
    searchBox(L("Find or add an item: name or ID", "Найти или добавить: имя или ID"));
    const char* en[5] = {"Keep", "Store", "Sell", "To cart", "From cart"};
    const char* ru[5] = {"Оставить", "На склад", "Продать", "В тележку", "Из тележки"};
    const float x0 = cx_ + 230.0f, step = 70.0f;
    pinned([&](float y) {
        label(cx_ + 4.0f, y, 200.0f, L("Item", "Предмет"), col::kWinAccent);
        for (int i = 0; i < 5; ++i) label(x0 + step * static_cast<float>(i), y, step - 4.0f, L(en[i], ru[i]), col::kWinAccent);
    });
    std::string removed;
    const std::vector<KoreTable::Row> rows = sorted(items_.rows());
    for (const KoreTable::Row& r : rows) {
        const bool all = lower(r.name) == "all";
        if (!all && !fits(allItems(), r.name, sectionSearch_)) continue;
        row([&](float y) {
            if (in_.hit(cx_, y, cw_ - 12.0f, kRow)) ui::panel(h_->sb, cx_, y, cw_ - 12.0f, kRow, col::kWinRowHover);
            label(cx_ + 4.0f, y, 220.0f, all ? L("All other items", "Все остальные предметы") : titled(named(allItems(), r.name), r.name, sectionSearch_), col::kWinText);
            std::string keep = arg(r.args, 0, "0");
            if (field("ik" + r.name, x0, y, 50.0f, keep)) {
                keep = word(keep);
                if (keep.empty() || number(keep)) items_.set(r.name, withArg(r.args, 0, keep)), touch("items_control.txt");
            }
            for (usize i = 1; i < 5; ++i) {
                const std::string a = arg(r.args, i, "0");
                if (check(x0 + step * static_cast<float>(i) + 14.0f, y, a != "0")) {
                    items_.set(r.name, withArg(r.args, i, a != "0" ? "0" : "1"));
                    touch("items_control.txt");
                }
            }
            if (!all && btn(cx_ + cw_ - 38.0f, y, 24.0f, "x")) removed = r.name;
        });
    }
    if (!removed.empty()) items_.remove(removed), touch("items_control.txt");
    if (sectionSearch_.size() < 2) return;
    header(L("Add from the list of items", "Добавить из списка предметов"));
    for (const Named* m : others(allItems(), sectionSearch_, items_))
        row([&](float y) {
            if (btn(cx_ + 4.0f, y, 24.0f, "+")) items_.set(m->name, {"0", "1", "0"}), touch("items_control.txt");
            label(cx_ + 36.0f, y, 300.0f, titled(m, m->name, sectionSearch_), col::kWinText);
        });
}

void BotWindow::drawPlugins() {
    // sys.txt: loadPlugins 2 = only the ones of loadPlugins_list
    std::vector<std::string> on;
    std::istringstream ss(sys_.get("loadPlugins_list"));
    for (std::string p; std::getline(ss, p, ',');) on.push_back(word(p));
    std::erase(on, std::string());
    auto listed = [&](const std::string& n) { return std::find(on.begin(), on.end(), n) != on.end(); };
    auto toggle = [&](const std::string& n) {
        if (listed(n)) std::erase(on, n);
        else on.push_back(n);
        std::string s;
        for (const std::string& p : on) s += (s.empty() ? "" : ",") + p;
        sys_.set("loadPlugins", "2");
        sys_.set("loadPlugins_list", s);
        touch("sys.txt");
    };
    struct P { const char *name, *en, *ru; };
    static constexpr P kBundled[] = {
        {"macro", "Macros and automacros (the Macros section)", "Макросы и автомакросы (раздел «Макросы»)"},
        {"profiles", "Several sets of settings", "Несколько наборов настроек"},
        {"breakTime", "Breaks by the clock", "Перерывы по расписанию"},
        {"busCommands", "Commands between several bots", "Команды между несколькими ботами"},
        {"busFollow", "Bots follow one another", "Боты следуют друг за другом"},
        {"busParty", "Bots gather in a party", "Боты собираются в группу"},
        {"wait4party", "Waits for the party", "Ждёт группу"}};
    header(L("Plugins that come with the bot", "Плагины в комплекте"));
    for (const P& p : kBundled)
        row([&](float y) {
            if (check(cx_ + 4.0f, y, listed(p.name))) toggle(p.name);
            label(cx_ + 28.0f, y, 120.0f, p.name, col::kWinText);
            label(cx_ + 156.0f, y, cw_ - 176.0f, L(p.en, p.ru), col::kWinTextDim);
        });
    header(L("Your own plugins", "Свои плагины"));
    const stdfs::path dir = u8path(root_) / "plugins";
    std::error_code ec;
    int n = 0;
    if (!stdfs::is_directory(dir, ec)) stdfs::create_directories(dir, ec);
    if (stdfs::is_directory(dir, ec))
        for (auto it = stdfs::directory_iterator(dir, ec); !ec && it != stdfs::directory_iterator(); it.increment(ec)) {
            const std::u8string u = it->is_directory(ec) ? it->path().filename().u8string()
                                    : it->path().extension() == ".pl" ? it->path().stem().u8string() : std::u8string();
            const std::string name(u.begin(), u.end());
            if (name.empty() || name[0] == '.') continue;
            ++n;
            row([&](float y) {
                if (check(cx_ + 4.0f, y, listed(name))) toggle(name);
                label(cx_ + 28.0f, y, 300.0f, name, col::kWinText);
            });
        }
    if (n == 0) hint(L("The folder is empty.", "Папка пока пустая."));
    const std::u8string shown = dir.u8string();
    hint(L("Folder: ", "Папка: ") + std::string(shown.begin(), shown.end()));
    hint(L("A plugin is a program with access to this computer: use only the ones you trust.",
           "Плагин это программа с доступом к этому компьютеру: ставьте только те, которым доверяете."));
}

void BotWindow::drawEverything() {
    searchBox(L("Find a setting", "Найти настройку"));
    for (const KoreConfig::Option& o : config_.options()) {
        // the account: this bot plays the character that is in the game, it never logs in
        if (std::any_of(std::begin(kPrivate), std::end(kPrivate), [&](const char* k) { return o.key == k; }) &&
            o.key != "storageAuto_password")
            continue;
        const OptionDef* d = nullptr;
        for (int i = 0; i < kOptionN; ++i)
            if (kOptions[i].type != 'h' && o.key == kOptions[i].key) d = &kOptions[i];
        const std::string about = d ? L(d->en, d->ru) : std::string();
        if (!contains(o.key, sectionSearch_) && !contains(o.value, sectionSearch_) &&
            about.find(sectionSearch_) == std::string::npos)
            continue;
        row([&](float y) {
            if (in_.hit(cx_, y, cw_ - 12.0f, kRow)) hoverKey_ = about.empty() ? o.key : o.key + ": " + about;
            label(cx_ + 4.0f, y, 260.0f, o.key, col::kWinText);
            std::string v = o.value;
            const bool secret = o.key == "storageAuto_password";
            if (secret && focus_ != "all." + o.key) v = std::string(o.value.size(), '*');
            if (secret && in_.mousePressed) v = o.value;
            if (nameField("all." + o.key, cx_ + 270.0f, y, cw_ - 270.0f - 18.0f, v, "", holds(o.key), o.key)) setOpt(o.key, v);
        });
    }
    if (rowN_ == 0) hint(L("Nothing found.", "Ничего не найдено."));
}

void BotWindow::openDoc(const std::string& name) {
    storeDoc();
    FileText* f = file(name);
    if (!f) return;
    docName_ = name;
    KoreText t;
    t.parse(f->text);
    doc_ = t.lines();
    if (doc_.empty()) doc_.emplace_back();
    docLine_ = 0;
    scroll_ = 0;
    focus_.clear();
}

// The editor's lines go back into their file, with its own line ends.
void BotWindow::storeDoc() {
    if (docName_.empty()) return;
    FileText* f = file(docName_);
    docName_.clear();
    if (!f) return;
    std::string s;
    const char* nl = f->text.find("\r\n") != std::string::npos ? "\r\n" : "\n";
    for (usize i = 0; i < doc_.size(); ++i) {
        s += doc_[i];
        if (i + 1 < doc_.size() || !doc_[i].empty()) s += nl;
    }
    std::string was = f->text;
    if (!was.empty() && was.back() != '\n') was += nl;
    if (s == was) return;
    f->text = std::move(s);
    f->dirty = true;
    parseAll();
}

void BotWindow::storeDocKeep() {
    const std::string name = docName_;
    storeDoc();
    docName_ = name;
}

void BotWindow::drawEditor() {
    if (section_ == Files) {
        std::vector<std::string> names;
        for (const FileText& f : files_) names.push_back(f.name);
        choice("file", cx_, cy_, 220.0f, docName_, names, names, [this](const std::string& n) { openDoc(n); });
        label(cx_ + 232.0f, cy_, cw_ - 240.0f, L("Every file of the bot as plain text.", "Любой файл бота обычным текстом."), col::kWinTextDim);
        cy_ += kRow + 4.0f;
        ch_ -= kRow + 4.0f;
    }
    const float lh = 18.0f, numW = 34.0f;
    ui::panel(h_->sb, cx_, cy_, cw_ - 12.0f, ch_, col::kWinField);
    ui::border(h_->sb, cx_, cy_, cw_ - 12.0f, ch_, col::kWinBorder, 1.0f);
    const int vis = std::max(1, static_cast<int>((ch_ - 4.0f) / lh));
    const float tx = cx_ + numW + 6.0f, room = cw_ - 12.0f - numW - 12.0f;
    const bool foc = focus_ == "doc";
    auto line = [&](int i) -> std::string& { return doc_[static_cast<usize>(i)]; };
    auto toLine = [&](int i, usize caret) {
        docLine_ = std::clamp(i, 0, static_cast<int>(doc_.size()) - 1);
        focus_ = "doc";
        edit_ = {};
        edit_.maxLen = 4000;
        edit_.value = line(docLine_);
        edit_.caret = std::min(caret, edit_.value.size());
        while (edit_.caret > 0 && edit_.caret < edit_.value.size() &&
               (static_cast<unsigned char>(edit_.value[edit_.caret]) & 0xC0) == 0x80)
            --edit_.caret;
    };
    bool moved = false;
    for (usize p = 0; (p = in_.text.find('\t', p)) != std::string::npos;) in_.text.replace(p, 1, "    ");  // a pasted tab
    if (foc) {
        const usize c = edit_.caret;
        if (in_.keyUp && docLine_ > 0) toLine(docLine_ - 1, c), moved = true;
        else if (in_.keyDown && docLine_ + 1 < static_cast<int>(doc_.size())) toLine(docLine_ + 1, c), moved = true;
        else if (in_.keyBackspace && c == 0 && docLine_ > 0) {
            const usize at = line(docLine_ - 1).size();
            line(docLine_ - 1) += line(docLine_);
            doc_.erase(doc_.begin() + docLine_);
            toLine(docLine_ - 1, at), moved = true;
        } else if (in_.keyDelete && c == edit_.value.size() && docLine_ + 1 < static_cast<int>(doc_.size())) {
            line(docLine_) += line(docLine_ + 1);
            doc_.erase(doc_.begin() + docLine_ + 1);
            toLine(docLine_, c), moved = true;
        } else if (in_.keyTab) {
            InputState t = in_;
            t.text = "    ";
            t.keyTab = false;
            edit_.hitFont = nullptr;
            edit_.update(t, true);
            line(docLine_) = edit_.value;
        } else if (in_.keyEnter || in_.text.find('\n') != std::string::npos) {
            // Enter, or a pasted text of several lines
            std::string add = in_.keyEnter ? "\n" : in_.text;
            std::erase(add, '\r');
            const std::string tail = edit_.value.substr(c);
            std::string cur = edit_.value.substr(0, c);
            std::string indent;
            if (in_.keyEnter)
                for (char ch : cur) {
                    if (ch != ' ' && ch != '\t') break;
                    indent += ch;
                }
            int at = docLine_;
            for (usize p = 0; p <= add.size();) {
                const usize n = std::min(add.find('\n', p), add.size());
                cur += add.substr(p, n - p);
                if (n == add.size()) break;
                line(at) = cur;
                doc_.insert(doc_.begin() + at + 1, std::string());
                ++at;
                cur = indent;
                p = n + 1;
            }
            line(at) = cur + tail;
            toLine(at, cur.size()), moved = true;
        }
        if (moved) {
            if (docLine_ < scroll_) scroll_ = docLine_;
            if (docLine_ >= scroll_ + vis) scroll_ = docLine_ - vis + 1;
        }
    }
    const int maxS = std::max(0, static_cast<int>(doc_.size()) - vis);
    if (in_.wheel != 0.0f && in_.hit(cx_, cy_, cw_, ch_)) scroll_ -= static_cast<int>(in_.wheel > 0 ? 3 : -3);
    scroll_ = std::clamp(scroll_, 0, maxS);
    auto shownTabs = [](std::string s) {
        for (usize i = 0; i < s.size(); ++i)
            if (s[i] == '\t') s.replace(i, 1, "    "), i += 3;
        return s;
    };
    for (int k = 0; k < vis && scroll_ + k < static_cast<int>(doc_.size()); ++k) {
        const int i = scroll_ + k;
        const float y = cy_ + 2.0f + lh * static_cast<float>(k), ty = y + (lh - 8.0f * kText) * 0.5f;
        const std::string num = std::to_string(i + 1);
        h_->font.draw(h_->sb, cx_ + numW - h_->font.width(num, 0.85f), ty, 0.85f, col::kWinTextDim, num);
        const std::string& raw = line(i);
        const usize first = raw.find_first_not_of(" \t");
        const bool comment = first != std::string::npos && raw[first] == '#';
        const u32 c = comment ? rgba(70, 130, 70) : col::kFieldText;
        if (in_.mousePressed && in_.hit(cx_, y, cw_ - 14.0f, lh)) {
            if (focus_ != "doc" || docLine_ != i) toLine(i, raw.size());
            moved = true;
        }
        if (focus_ == "doc" && docLine_ == i) {
            ui::panel(h_->sb, cx_ + numW + 2.0f, y, cw_ - 16.0f - numW, lh, rgba(0x67, 0x8B, 0xD4, 24));
            usize from = 0;
            auto w = [&](usize a, usize b) { return h_->font.width(shownTabs(edit_.value.substr(a, b - a)), kText); };
            while (from < edit_.caret && w(from, edit_.caret) > room) {
                ++from;
                while (from < edit_.value.size() && (static_cast<unsigned char>(edit_.value[from]) & 0xC0) == 0x80) ++from;
            }
            if (!(foc && moved)) {
                edit_.hitFont = nullptr;
                if (in_.mousePressed && in_.hit(cx_, y, cw_ - 14.0f, lh)) {  // the letter under the cursor, tabs included
                    const float mx = static_cast<float>(in_.mouseX) - tx;
                    usize best = from;
                    for (usize p = from; p <= edit_.value.size(); ++p) {
                        if (p < edit_.value.size() && (static_cast<unsigned char>(edit_.value[p]) & 0xC0) == 0x80) continue;
                        if (std::abs(w(from, p) - mx) < std::abs(w(from, best) - mx)) best = p;
                    }
                    edit_.caret = best;
                } else if (!in_.keyTab) {
                    edit_.update(in_, true);
                    line(i) = edit_.value;
                }
                from = std::min(from, edit_.caret);
            }
            h_->font.draw(h_->sb, tx, ty, kText, c, clip(shownTabs(edit_.value.substr(from)), kText, room));
            if (std::fmod(h_->time, 1.0) < 0.5)
                h_->sb.draw(tx + std::min(room, w(from, edit_.caret)), ty - 2.0f, 1.5f, 12.0f, col::kFieldText);
        } else {
            h_->font.draw(h_->sb, tx, ty, kText, c, clip(shownTabs(raw), kText, room));
        }
    }
    if (foc && in_.mousePressed && !in_.hit(cx_, cy_, cw_, ch_)) focus_.clear();
    // a click under the last line: its end
    if (in_.mousePressed && !moved && in_.hit(cx_, cy_, cw_ - 14.0f, ch_)) toLine(static_cast<int>(doc_.size()) - 1, doc_.back().size());
    if (maxS > 0) {
        const float sx = cx_ + cw_ - 8.0f, th = std::max(20.0f, ch_ * static_cast<float>(vis) / static_cast<float>(doc_.size()));
        const float my = static_cast<float>(in_.mouseY);
        const float at = cy_ + (ch_ - th) * static_cast<float>(scroll_) / static_cast<float>(maxS);
        if (!in_.mouseDown) sbDrag_ = false;
        if (in_.mousePressed && in_.hit(sx - 2.0f, cy_, 12.0f, ch_)) sbDrag_ = true, sbGrab_ = my >= at && my < at + th ? my - at : th * 0.5f;
        if (sbDrag_) scroll_ = static_cast<int>(std::lround(std::clamp((my - sbGrab_ - cy_) / std::max(1.0f, ch_ - th), 0.0f, 1.0f) * static_cast<float>(maxS)));
        ui::panel(h_->sb, sx, cy_, 7.0f, ch_, rgba(0, 0, 0, 30));
        ui::panel(h_->sb, sx, at, 7.0f, th, rgba(0x82, 0x94, 0xC8, 220));
    }
    // typed text is kept a moment after the last key, as the other fields do
    if (foc && (!in_.text.empty() || in_.keyBackspace || in_.keyDelete || in_.keyEnter || in_.keyTab)) {
        storeDocKeep();
    }
}

// One line of the bot, broken at spaces where it does not fit.
// The colours of the bot's console (consolecolors.txt of the character: "<domain> <colour>" by sections), made darker
// for the light field. Domains the file does not name get one of ours.
u32 BotWindow::logColor(const BotCore::Line& l) {
    static const std::map<std::string, u32> kColors = {
        {"red", rgba(208, 32, 32)},     {"darkred", rgba(150, 24, 24)},    {"yellow", rgba(176, 116, 0)},
        {"brown", rgba(146, 84, 20)},   {"green", rgba(24, 140, 44)},      {"darkgreen", rgba(16, 104, 60)},
        {"cyan", rgba(0, 124, 160)},    {"darkcyan", rgba(84, 134, 150)},  {"blue", rgba(36, 84, 204)},
        {"darkblue", rgba(28, 52, 140)}, {"magenta", rgba(190, 30, 130)},  {"darkmagenta", rgba(150, 96, 140)},
        {"grey", col::kWinTextDim},     {"gray", col::kWinTextDim},        {"darkgrey", col::kWinTextDim}};
    static const std::map<std::string, u32> kOurs = {
        {"message/exp", rgba(120, 60, 190)},       {"message/inventory", rgba(36, 84, 204)}, {"message/route", rgba(70, 100, 130)},
        {"message/ai_attack", rgba(0, 104, 130)},  {"message/emotion", col::kWinTextDim},    {"message/parseMsg_presence", col::kWinTextDim},
        {"message/skill", rgba(176, 116, 0)},      {"message/parseMsg/upgrade", rgba(24, 140, 44)}, {"message/party", rgba(146, 84, 20)}};
    if (l.type == 'i') return col::kWinAccent;
    if (l.type == 's') return kColors.at("green");
    const FileText* f = file("consolecolors.txt");
    if (f && f->text != logRules_) {
        logRules_ = f->text;
        logColors_.clear();
        std::istringstream ss(logRules_);
        std::string section, name, colour;
        for (std::string one; std::getline(ss, one);) {
            if (one.empty() || one[0] == '#') continue;
            if (one[0] == '[') {
                section = one.substr(1, one.find(']') - 1);
                continue;
            }
            std::istringstream words(one);
            if (!(words >> name >> colour)) continue;
            if (name == "useColors") logColors_["off"] = colour == "0" ? 1 : 0;
            colour = colour.substr(0, colour.find('/'));
            const auto it = kColors.find(colour);
            logColors_[section + "/" + name] = it != kColors.end() ? it->second : 0;
        }
    }
    if (const auto off = logColors_.find("off"); off != logColors_.end() && off->second != 0) return col::kWinText;
    const std::string section = l.type == 'e' ? "error/" : l.type == 'w' ? "warning/" : l.type == 'd' ? "debug/" : "message/";
    for (const std::string& key : {section + l.domain, section + "default"}) {
        if (const auto it = logColors_.find(key); it != logColors_.end()) return it->second != 0 ? it->second : col::kWinText;
        if (const auto it = kOurs.find(key); it != kOurs.end()) return it->second;
    }
    return l.type == 'e' ? kColors.at("red") : l.type == 'w' ? kColors.at("yellow") : l.type == 'd' ? col::kWinTextDim : col::kWinText;
}

void BotWindow::pushRows(const BotCore::Line& l, float width) {
    const u32 c = logColor(l);
    std::string rest = l.text;
    do {
        std::string part = clip(rest, kLogText, width);
        if (part.size() < rest.size()) {
            const usize sp = part.rfind(' ');
            if (sp != std::string::npos && sp > part.size() / 2) part.resize(sp + 1);
            if (part.empty()) part = rest;
        }
        log_.push_back({part, c});
        if (logUp_ > 0) ++logUp_;  // reading older lines: they stay in place
        rest.erase(0, part.size());
    } while (!rest.empty());
    while (log_.size() > 3000) log_.pop_front();
}

void BotWindow::drawLog() {
    const float h = ch_ - kRow - 6.0f, w = cw_ - 4.0f, rowH = 14.0f, textW = w - 24.0f;
    ui::panel(h_->sb, cx_, cy_, w, h, col::kWinField);
    ui::border(h_->sb, cx_, cy_, w, h, col::kWinBorder, 1.0f);

    if (core) {
        const auto& lines = core->lines();
        if (logW_ != textW) log_.clear(), logW_ = textW, logSeen_ = 0, logUp_ = 0;
        const u64 fresh = std::min<u64>(core->lineCount() - logSeen_, lines.size());
        for (usize i = lines.size() - static_cast<usize>(fresh); i < lines.size(); ++i) pushRows(lines[i], textW);
        logSeen_ = core->lineCount();
    }
    const int vis = std::max(1, static_cast<int>((h - 8.0f) / rowH)), n = static_cast<int>(log_.size()), maxUp = std::max(0, n - vis);
    if (in_.wheel != 0.0f && in_.hit(cx_, cy_, w, h)) logUp_ += in_.wheel > 0 ? 3 : -3;
    logUp_ = std::clamp(logUp_, 0, maxUp);
    if (n == 0)
        label(cx_ + 8.0f, cy_ + 4.0f, w - 20.0f,
              L("Here the bot writes what it does and why.", "Здесь бот пишет, что он делает и почему."), col::kWinTextDim);
    for (int i = 0; i < std::min(vis, n); ++i) {
        const LogRow& r = log_[static_cast<usize>(std::max(0, n - vis - logUp_) + i)];
        // numbers (damage, amounts, cells) stand out in the usual dark text
        const bool plain = r.color == col::kWinText || r.color == col::kWinTextDim || r.color == col::kWinAccent;
        float x = cx_ + 8.0f;
        for (usize at = 0; at < r.text.size();) {
            const auto num = [&](usize k) {  // not those inside a name: prt_fild08
                while (k > 0 && r.text[k] >= '0' && r.text[k] <= '9' && r.text[k - 1] >= '0' && r.text[k - 1] <= '9') --k;
                return r.text[k] >= '0' && r.text[k] <= '9' && (k == 0 || !std::isalpha(static_cast<unsigned char>(r.text[k - 1])));
            };
            usize end = at + 1;
            while (end < r.text.size() && (plain || num(end) == num(at))) ++end;
            const std::string part = r.text.substr(at, end - at);
            h_->font.draw(h_->sb, x, cy_ + 7.0f + rowH * static_cast<float>(i), kLogText, !plain && num(at) ? col::kWinText : r.color, part);
            x += h_->font.width(part, kLogText);
            at = end;
        }
    }
    if (maxUp > 0) {
        const float tx = cx_ + w - 10.0f, ty = cy_ + 3.0f, tall = h - 6.0f;
        const float th = std::max(20.0f, tall * static_cast<float>(vis) / static_cast<float>(n));
        const float my = static_cast<float>(in_.mouseY);
        auto thumb = [&] { return ty + (tall - th) * (1.0f - static_cast<float>(logUp_) / static_cast<float>(maxUp)); };
        if (!in_.mouseDown) sbDrag_ = false;
        if (in_.mousePressed && in_.hit(tx - 2.0f, ty, 12.0f, tall)) {
            sbDrag_ = true;
            sbGrab_ = my >= thumb() && my < thumb() + th ? my - thumb() : th * 0.5f;
        }
        if (sbDrag_) {
            const float at = std::clamp((my - sbGrab_ - ty) / std::max(1.0f, tall - th), 0.0f, 1.0f);
            logUp_ = static_cast<int>(std::lround((1.0f - at) * static_cast<float>(maxUp)));
        }
        ui::panel(h_->sb, tx, ty, 7.0f, tall, rgba(0, 0, 0, 30));
        ui::panel(h_->sb, tx, thumb(), 7.0f, th, rgba(0x82, 0x94, 0xC8, 220));
    }

    const float y = cy_ + ch_ - kRow;
    const bool runs = core && core->state() == BotCore::State::Running;
    bool enter = false;
    field("command", cx_, y, cw_ - 110.0f, command_, L("Bot command, for example: ai pause", "Команда боту, например: ai pause"), &enter);
    if (btn(cx_ + cw_ - 104.0f, y, 100.0f, L("Send", "Отправить"), runs && !command_.empty())) enter = true;
    if (enter && !command_.empty()) {
        if (runs && send && send(command_)) {
            core->say('i', "> " + command_);
            command_.clear();
        } else {
            say(L("The bot is not running.", "Бот не запущен."), true);
        }
        focus_ = "command";  // the next one can be typed at once
        edit_ = {};
        edit_.maxLen = 2000;
        edit_.value = command_;
        edit_.caret = command_.size();
        logUp_ = 0;
    }
}

void BotWindow::follow() {
    if (!core || core->state() != BotCore::State::Running || h_->time < followAt_) return;
    followAt_ = h_->time + 1.0;
    if (docName_ == "config.txt" || std::any_of(files_.begin(), files_.end(), [](const FileText& f) { return f.dirty; })) return;
    FileText* f = file("config.txt");
    std::string own;
    if (!f || !readFile(u8path(dir_) / f->name, own) || own.empty() || own == f->text) return;
    f->text = std::move(own);
    config_.parse(f->text);
}

// ---- the window -----------------------------------------------------------------------------------------------------

void BotWindow::draw(const Host& host, float x, float y, float w, float hgt) {
    h_ = &host;
    in_ = host.in;
    if (!menu_.owner.empty() && menu_.owner != focus_) menu_ = {};
    if (!menu_.id.empty()) {  // the menu takes the mouse; names offered for a field only what is over them
        if (menu_.owner.empty() || host.in.hit(mx_, my_, mw_, mh_)) {
            in_.mousePressed = false;
            in_.wheel = 0.0f;
        }
        if (!menu_.owner.empty()) {
            in_.keyUp = in_.keyDown = false;
            if (menu_.sel >= 0) in_.keyEnter = false;
        }
    }
    hoverKey_.clear();
    follow();
    SpriteBatch& sb = host.sb;
    const float bottomH = 50.0f, bodyH = hgt - bottomH;

    // the sections
    ui::panel(sb, x + 4.0f, y + 4.0f, kSide - 4.0f, bodyH - 8.0f, col::kWinContent);
    const float sh = std::min(28.0f, (bodyH - 12.0f) / static_cast<float>(SectionN));
    for (int i = 0; i < SectionN; ++i) {
        const float sy = y + 6.0f + sh * static_cast<float>(i);
        const bool hov = in_.hit(x + 4.0f, sy, kSide - 4.0f, sh);
        if (i == section_) ui::panel(sb, x + 5.0f, sy, kSide - 6.0f, sh - 2.0f, col::kWinSelect);
        else if (hov) ui::panel(sb, x + 5.0f, sy, kSide - 6.0f, sh - 2.0f, col::kWinRowHover);
        label(x + 12.0f, sy + (sh - 2.0f - kRow) * 0.5f, kSide - 20.0f, L(kSections[i].en, kSections[i].ru),
              i == section_ ? col::kWinAccent : col::kWinText, 1.0f);
        if (hov && in_.mousePressed && i != section_) goTo(i);
    }

    cx_ = x + kSide + 8.0f, cy_ = y + 6.0f, cw_ = w - kSide - 14.0f, ch_ = bodyH - 12.0f;
    switch (section_) {
        case Fight:
            tabs({L("Attack", "Атака"), L("Equipment", "Экипировка"), L("Following", "Следование")});
            optionsOf(Fight, tab_);
            if (tab_ == 1) blocksOf("equipAuto", L("Change equipment by a condition", "Менять экипировку по условию"), "");
            endRows();
            break;
        case Monsters:
            tabs({L("What to do", "Что делать"), L("Who goes first", "Кого бить первым")});
            if (tab_ == 0) drawMonsters();
            else drawPriority();
            endRows();
            break;
        case Skills:
            tabs({L("Attack", "Атака"), L("On myself", "На себя"), L("On the party", "На группу"), L("Combos", "Комбо"), L("Commands", "Команды")});
            if (tab_ == 0) blocksOf("attackSkillSlot", L("Attack skills, checked from top to bottom", "Умения атаки, проверяются сверху вниз"), L("Skill name, for example Bash", "Название умения, например Bash"));
            if (tab_ == 1) blocksOf("useSelf_skill", L("Skills on myself: buffs, healing", "Умения на себя: усиления, лечение"), L("Skill name, for example Heal", "Название умения, например Heal"));
            if (tab_ == 2) blocksOf("partySkill", L("Skills on party members", "Умения на членов группы"), L("Skill name, for example Blessing", "Название умения, например Blessing"));
            if (tab_ == 3) blocksOf("attackComboSlot", L("A skill right after another skill", "Умение сразу после другого умения"), L("Skill name", "Название умения"));
            if (tab_ == 4) blocksOf("doCommand", L("A bot command by a condition", "Команда бота по условию"), L("Command, for example c hello", "Команда, например c hello"));
            endRows();
            break;
        case Healing:
            optionsOf(Healing, 0);
            blocksOf("useSelf_item", L("Use items", "Использовать предметы"), L("Item names, separated by commas", "Названия предметов через запятую"));
            endRows();
            break;
        case Items:
            tabs({L("General", "Общее"), L("Picking up", "Подбор"), L("Store and sell", "Склад и продажа")});
            if (tab_ == 0) optionsOf(Items, 0);
            else if (tab_ == 1) drawPickup();
            else drawItemRules();
            endRows();
            break;
        case Map: optionsOf(Map, 0); endRows(); break;
        case Safety:
            tabs({L("Teleport", "Телепорт"), L("Leaving the game", "Выход из игры"), L("Other players", "Другие игроки")});
            optionsOf(Safety, tab_);
            endRows();
            break;
        case Town:
            tabs({L("Storage and selling", "Склад и продажа"), L("Buying", "Покупка"), L("From the storage", "Со склада")});
            if (tab_ == 0) hint(L("What to store and what to sell: Items, the \"Store and sell\" tab.", "Что на склад, а что продать: раздел «Предметы», вкладка «Склад и продажа».")), optionsOf(Town, 0);
            if (tab_ == 1) blocksOf("buyAuto", L("Buy when it runs out", "Докупать, когда кончается"), L("Item name", "Название предмета"));
            if (tab_ == 2) blocksOf("getAuto", L("Take from the storage when it runs out", "Брать со склада, когда кончается"), L("Item name", "Название предмета"));
            endRows();
            break;
        case Macros:
        case Files: drawEditor(); break;
        case Plugins: drawPlugins(); endRows(); break;
        case All: drawEverything(); endRows(); break;
        case Log: drawLog(); break;
        default: break;
    }

    // the bottom: a line of text, then start and the files on the left, Apply / Cancel on the right (S. 23.12)
    const float ty = y + bodyH - 2.0f, by = ty + 20.0f;
    sb.draw(x + 4.0f, ty, w - 8.0f, 1.0f, col::kWinBorder);
    float bx = x + 6.0f;
    const auto next = [&](float bw, const std::string& text) {
        const bool hit = btn(bx, by, bw, text);
        bx += bw + 4.0f;
        return hit;
    };
    using State = BotCore::State;
    const State st = core && BotCore::available() ? core->state() : State::Off;
    if (st == State::Off) {
        if (next(90.0f, L("Start", "Старт"))) {
            if (!core || !BotCore::available()) {
                say(L("This version of the game has no bot for your system yet.", "В этой версии игры ещё нет бота для вашей системы."), true);
            } else {
                // the bot reads and writes files of this character only: all of them must be there
                std::error_code ec;
                for (FileText& f : files_)
                    if (!stdfs::exists(u8path(dir_) / f.name, ec)) f.dirty = true;
                apply();
                if (section_ != Log) goTo(Log);
                if (start) start();
            }
        }
    } else if (next(90.0f, core->stopping() ? L("Stopping", "Остановка") : L("Stop", "Стоп")) && stop) {
        stop();
    }
    bx += 8.0f;
    if (askFolder) {  // phones and Xbox have only the window itself (S. 23.12)
        if (next(96.0f, L("Load...", "Загрузить..."))) picking_ = 1, askFolder();
        if (next(96.0f, L("Save as...", "Сохранить..."))) picking_ = 2, askFolder();
    }
    if (next(130.0f, L("Another character", "Другой персонаж"))) otherChars(std::max(bx - 4.0f, x + 270.0f), by);
    const bool changed = std::any_of(files_.begin(), files_.end(), [](const FileText& f) { return f.dirty; });
    if (btn(x + w - 208.0f, by, 99.0f, L("Apply", "Применить"), changed)) apply();
    if (btn(x + w - 105.0f, by, 99.0f, L("Cancel", "Отменить"), changed)) cancel();
    const float tw = w - 24.0f;
    if (!status_.empty() && host.time - statusAt_ < 6.0) label(x + 10.0f, ty - 2.0f, tw, status_, statusBad_ ? rgba(200, 40, 40) : rgba(30, 130, 50));
    else if (!hoverKey_.empty()) label(x + 10.0f, ty - 2.0f, tw, hoverKey_, col::kWinTextDim);
    else label(x + 10.0f, ty - 2.0f, tw, who_.substr(0, who_.rfind(" (")) + (changed ? L(": the changes are not applied yet", ": изменения ещё не применены") : ""),
               changed ? rgba(170, 100, 0) : col::kWinTextDim);

    drawMenu(y + hgt);
    h_ = nullptr;
}

}  // namespace uaro::bot
