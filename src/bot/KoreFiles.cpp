#include "bot/KoreFiles.hpp"

#include <algorithm>
#include <cctype>

namespace uaro::bot {

namespace {
bool space(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\f' || c == '\v'; }
std::string trimmed(const std::string& s) {
    usize a = 0, b = s.size();
    while (a < b && space(s[a])) ++a;
    while (b > a && space(s[b - 1])) --b;
    return s.substr(a, b - a);
}
std::string indentOf(const std::string& s) {
    usize a = 0;
    while (a < s.size() && space(s[a])) ++a;
    return s.substr(0, a);
}
std::string lower(std::string_view s) {
    std::string r(s);
    for (char& c : r)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return r;
}
std::vector<std::string> words(const std::string& s) {
    std::vector<std::string> out;
    for (usize i = 0; i < s.size();) {
        while (i < s.size() && space(s[i])) ++i;
        const usize a = i;
        while (i < s.size() && !space(s[i])) ++i;
        if (i > a) out.push_back(s.substr(a, i - a));
    }
    return out;
}
// one line of a file: a pasted line break must not start a new option
std::string oneLine(std::string s) {
    for (char& c : s)
        if (c == '\n' || c == '\r') c = ' ';
    return trimmed(s);
}
bool digit(char c) { return c >= '0' && c <= '9'; }
}  // namespace

void KoreText::parse(std::string_view t) {
    lines_.clear();
    bom_ = t.substr(0, 3) == "\xEF\xBB\xBF";
    if (bom_) t.remove_prefix(3);
    crlf_ = t.find("\r\n") != std::string_view::npos;
    lastEol_ = t.empty() || t.back() == '\n';
    while (!t.empty()) {
        const usize n = t.find('\n');
        std::string_view l = t.substr(0, n);
        if (!l.empty() && l.back() == '\r') l.remove_suffix(1);
        lines_.emplace_back(l);
        if (n == std::string_view::npos) break;
        t.remove_prefix(n + 1);
    }
}

std::string KoreText::str() const {
    std::string out = bom_ ? "\xEF\xBB\xBF" : "";
    for (usize i = 0; i < lines_.size(); ++i) {
        out += lines_[i];
        if (i + 1 < lines_.size() || lastEol_) out += crlf_ ? "\r\n" : "\n";
    }
    return out;
}

// ---- config.txt -----------------------------------------------------------------------------------------------------

void KoreConfig::parse(std::string_view text) {
    KoreText::parse(text);
    index();
}

void KoreConfig::index() {
    info_.assign(lines_.size(), {});
    bool comment = false, block = false;
    for (usize i = 0; i < lines_.size(); ++i) {
        const std::string l = trimmed(lines_[i]);
        Info& f = info_[i];
        if (l.empty() || l[0] == '#') continue;
        if (!comment && l.rfind("/*", 0) == 0) {
            comment = true;
            continue;
        }
        if (comment) {
            if (l.size() >= 2 && l.compare(l.size() - 2, 2, "*/") == 0) comment = false;
            continue;
        }
        auto split = [&f](const std::string& s) {
            const usize sp = s.find(' ');
            f.key = s.substr(0, sp);
            f.value = sp == std::string::npos ? std::string() : trimmed(s.substr(sp + 1));
        };
        if (!block && l.back() == '{') {
            split(trimmed(l.substr(0, l.size() - 1)));
            f.kind = Kind::Open;
            block = true;
        } else if (block && l == "}") {
            f.kind = Kind::Close;
            f.inBlock = true;
            block = false;
        } else {
            split(l);
            if (f.key.rfind("!include", 0) == 0) continue;  // stays as it is
            f.kind = Kind::Option;
            f.inBlock = block;
        }
    }
}

bool KoreConfig::has(const std::string& key) const {
    return std::any_of(info_.begin(), info_.end(),
                       [&](const Info& f) { return f.kind == Kind::Option && !f.inBlock && f.key == key; });
}

std::string KoreConfig::get(const std::string& key) const {
    for (usize i = info_.size(); i-- > 0;)
        if (info_[i].kind == Kind::Option && !info_[i].inBlock && info_[i].key == key) return info_[i].value;
    return {};
}

void KoreConfig::set(const std::string& key, const std::string& value) {
    const std::string v = oneLine(value);
    for (usize i = info_.size(); i-- > 0;)
        if (info_[i].kind == Kind::Option && !info_[i].inBlock && info_[i].key == key) {
            if (info_[i].value == v) return;
            lines_[i] = indentOf(lines_[i]) + key + (v.empty() ? "" : " " + v);
            info_[i].value = v;
            return;
        }
    lines_.push_back(key + (v.empty() ? "" : " " + v));
    lastEol_ = true;
    index();
}

std::vector<KoreConfig::Option> KoreConfig::options() const {
    std::vector<Option> out;
    for (const Info& f : info_)
        if (f.kind == Kind::Option && !f.inBlock) {
            std::erase_if(out, [&](const Option& o) { return o.key == f.key; });
            out.push_back({f.key, f.value});
        }
    return out;
}

int KoreConfig::blockEnd(int open) const {
    for (usize i = static_cast<usize>(open) + 1; i < info_.size(); ++i)
        if (info_[i].kind == Kind::Close) return static_cast<int>(i);
    return static_cast<int>(info_.size());  // never closed
}

std::vector<KoreConfig::Block> KoreConfig::blocks(const std::string& name) const {
    std::vector<Block> out;
    for (usize i = 0; i < info_.size(); ++i)
        if (info_[i].kind == Kind::Open && (name.empty() || info_[i].key == name))
            out.push_back({info_[i].key, info_[i].value, static_cast<int>(i), blockEnd(static_cast<int>(i))});
    return out;
}

std::string KoreConfig::blockGet(const Block& b, const std::string& key) const {
    for (int i = b.close - 1; i > b.open; --i)
        if (info_[static_cast<usize>(i)].kind == Kind::Option && info_[static_cast<usize>(i)].key == key)
            return info_[static_cast<usize>(i)].value;
    return {};
}

std::vector<KoreConfig::Option> KoreConfig::blockOptions(const Block& b) const {
    std::vector<Option> out;
    for (int i = b.open + 1; i < b.close; ++i) {
        const Info& f = info_[static_cast<usize>(i)];
        if (f.kind == Kind::Option) out.push_back({f.key, f.value});
    }
    return out;
}

void KoreConfig::blockSet(int open, const std::string& key, const std::string& value) {
    const std::string v = oneLine(value);
    const int end = blockEnd(open);
    for (int i = end - 1; i > open; --i) {
        const usize n = static_cast<usize>(i);
        if (info_[n].kind != Kind::Option || info_[n].key != key) continue;
        if (info_[n].value == v) return;
        lines_[n] = indentOf(lines_[n]) + key + (v.empty() ? "" : " " + v);
        info_[n].value = v;
        return;
    }
    if (v.empty()) return;  // nothing to say
    lines_.insert(lines_.begin() + end, "\t" + key + " " + v);
    index();
}

void KoreConfig::blockValue(int open, const std::string& value) {
    const usize n = static_cast<usize>(open);
    const std::string v = oneLine(value);
    if (info_[n].value == v) return;
    lines_[n] = indentOf(lines_[n]) + info_[n].key + (v.empty() ? "" : " " + v) + " {";
    info_[n].value = v;
}

int KoreConfig::blockAdd(const std::string& name, const std::string& value) {
    const std::vector<Block> same = blocks(name);
    usize at = lines_.size();
    if (!same.empty()) at = std::min(lines_.size(), static_cast<usize>(same.back().close) + 1);
    const std::string v = oneLine(value);
    const std::vector<std::string> add = {"", name + (v.empty() ? "" : " " + v) + " {", "}"};
    lines_.insert(lines_.begin() + static_cast<std::ptrdiff_t>(at), add.begin(), add.end());
    lastEol_ = true;
    index();
    return static_cast<int>(at) + 1;
}

void KoreConfig::blockRemove(int open) {
    const int end = std::min(blockEnd(open) + 1, static_cast<int>(lines_.size()));
    lines_.erase(lines_.begin() + open, lines_.begin() + end);
    // the blank line blockAdd put before it
    if (open > 0 && trimmed(lines_[static_cast<usize>(open) - 1]).empty() &&
        (open >= static_cast<int>(lines_.size()) || trimmed(lines_[static_cast<usize>(open)]).empty() ||
         (open > 1 && trimmed(lines_[static_cast<usize>(open) - 2]) == "}")))
        lines_.erase(lines_.begin() + open - 1);
    index();
}

int KoreConfig::blockMove(int open, int dir) {
    const std::vector<Block> all = blocks(info_[static_cast<usize>(open)].key);
    int i = 0;
    while (i < static_cast<int>(all.size()) && all[static_cast<usize>(i)].open != open) ++i;
    const int j = i + dir;
    if (i >= static_cast<int>(all.size()) || j < 0 || j >= static_cast<int>(all.size())) return open;
    const Block& a = all[static_cast<usize>(std::min(i, j))];
    const Block& b = all[static_cast<usize>(std::max(i, j))];
    if (b.close >= static_cast<int>(lines_.size())) return open;  // unclosed: leave it alone
    auto cut = [&](int from, int to) {
        return std::vector<std::string>(lines_.begin() + from, lines_.begin() + to);
    };
    const std::vector<std::string> la = cut(a.open, a.close + 1), mid = cut(a.close + 1, b.open),
                                   lb = cut(b.open, b.close + 1);
    std::vector<std::string> out = lb;
    out.insert(out.end(), mid.begin(), mid.end());
    out.insert(out.end(), la.begin(), la.end());
    std::copy(out.begin(), out.end(), lines_.begin() + a.open);
    index();
    return dir < 0 ? a.open : a.open + static_cast<int>(lb.size() + mid.size());
}

// ---- the lists ------------------------------------------------------------------------------------------------------

void KoreTable::parse(std::string_view text) {
    KoreText::parse(text);
    index();
}

void KoreTable::index() {
    rows_.clear();
    for (usize i = 0; i < lines_.size(); ++i) {
        const std::string& raw = lines_[i];
        if (raw.empty() || raw[0] == '#') continue;
        const std::string l = trimmed(raw);
        if (l.empty()) continue;
        std::string name, args;
        if (kind_ == Kind::Priority) {
            name = l;
        } else if (kind_ == Kind::Pickup) {
            const usize sp = l.rfind(' ');
            if (sp == std::string::npos) continue;
            name = l.substr(0, sp), args = l.substr(sp + 1);
        } else if (kind_ == Kind::Monsters && l.find('\t') != std::string::npos) {
            const usize t = l.find('\t');
            name = l.substr(0, t), args = l.substr(t);
        } else if (kind_ == Kind::Items && (l[0] == '"' || l[0] == '\'' || l[0] == '`') &&
                   l.find(l[0], 1) != std::string::npos) {
            const usize q = l.find(l[0], 1);
            name = l.substr(1, q - 1), args = l.substr(q + 1);
        } else {  // the name ends where a number starts after a space
            for (usize p = 1; p + 1 < l.size(); ++p) {
                const char c = l[p + 1];
                const bool num = digit(c) || (kind_ == Kind::Monsters && (c == '-' || c == '.'));
                if (space(l[p]) && num) {
                    name = l.substr(0, p), args = l.substr(p + 1);
                    break;
                }
            }
        }
        name = trimmed(name);
        if (!name.empty()) rows_.push_back({name, words(args), static_cast<int>(i)});
    }
}

const KoreTable::Row* KoreTable::find(std::string_view name) const {
    const std::string n = lower(name);
    for (usize i = rows_.size(); i-- > 0;)
        if (lower(rows_[i].name) == n) return &rows_[i];
    return nullptr;
}

std::string KoreTable::format(const std::string& name, const std::vector<std::string>& args,
                              const std::string& old) const {
    if (kind_ == Kind::Priority) return name;
    std::string sep = " ";
    std::string shown = name;
    bool number = false;  // "Card 2": the bot would end the name at the number
    for (usize p = 1; p < name.size(); ++p)
        if (space(name[p - 1]) && (digit(name[p]) || name[p] == '-' || name[p] == '.')) number = true;
    if (kind_ == Kind::Monsters && (number || old.find('\t') != std::string::npos)) sep = "\t";
    if (kind_ == Kind::Items && (number || (!old.empty() && old[0] == '"'))) shown = '"' + name + '"';
    std::string s = shown + sep;
    for (usize i = 0; i < args.size(); ++i) s += (i ? " " : "") + args[i];
    return s;
}

void KoreTable::set(const std::string& rawName, const std::vector<std::string>& args) {
    const std::string name = oneLine(rawName);
    if (name.empty()) return;
    if (const Row* r = find(name)) {
        if (r->args == args) return;
        std::string& l = lines_[static_cast<usize>(r->line)];
        l = format(r->name, args, l);
    } else {
        lines_.push_back(format(name, args, {}));
        lastEol_ = true;
    }
    index();
}

void KoreTable::remove(std::string_view name) {
    const std::string n = lower(name);
    for (usize i = rows_.size(); i-- > 0;)
        if (lower(rows_[i].name) == n) lines_.erase(lines_.begin() + rows_[i].line);
    index();
}

void KoreTable::move(std::string_view name, int dir) {
    const Row* r = find(name);
    if (!r) return;
    const std::ptrdiff_t i = r - rows_.data(), j = i + dir;
    if (j < 0 || j >= static_cast<std::ptrdiff_t>(rows_.size())) return;
    std::swap(lines_[static_cast<usize>(rows_[static_cast<usize>(i)].line)],
              lines_[static_cast<usize>(rows_[static_cast<usize>(j)].line)]);
    index();
}

}  // namespace uaro::bot
