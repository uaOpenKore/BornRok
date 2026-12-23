#include "patcher/PatcherConfig.hpp"

#include <algorithm>
#include <cctype>

#include "core/Types.hpp"
#include "patcher/GDriveUrl.hpp"

namespace uaro {
namespace {

std::string trim(const std::string& s) {
    usize a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

}  // namespace

PatcherConfig PatcherConfig::defaults() {
    // Baked into the exe (used when no on-disk patcher/patcher.cfg overrides it). Mirrors are tried in
    // order; the GDrive open?id= link is resolved to a direct-download URL by GDriveUrl (S.).
    return PatcherConfig{{
        // Primary: the real downloads.list on Google Drive. STATIC id (S. 2026-07-08 -- won't change
        // again). Each row carries a per-file Drive mirror.
        "https://drive.google.com/open?id=16DbJROqte1a-gHnJ9y3hlBztLGbtMfWi",
        "http://patcher.bornrok.com/downloads.list",
        "https://patcher.bornrok.com/downloads.list",
        "https://patcher.uaro.kiev.ua/downloads.list",  // the same content (S. 23.12)
    }};
}

bool PatcherConfig::upgradeOldDefaults() {
    static const std::vector<std::string> kOld = {
        "https://drive.google.com/open?id=16DbJROqte1a-gHnJ9y3hlBztLGbtMfWi",
        "http://patcher.bornrok.com/downloads.list",
        "https://patcher.bornrok.com/downloads.list",
    };
    if (manifestUrls != kOld) return false;
    *this = defaults();
    return true;
}

std::vector<std::string> PatcherConfig::fileServers(const std::string& usedUrl) const {
    std::vector<std::string> out;
    auto add = [&](const std::string& url) {
        if (!url.empty() && gdriveFileId(url).empty() && std::find(out.begin(), out.end(), url) == out.end())
            out.push_back(url);
    };
    add(usedUrl);
    for (const std::string& url : manifestUrls) {
        const bool plain = url.rfind("http://", 0) == 0;
        if (plain && std::find(manifestUrls.begin(), manifestUrls.end(), "https://" + url.substr(7)) != manifestUrls.end())
            continue;
        add(url);
    }
    return out;
}

PatcherConfig PatcherConfig::parse(const std::string& text) {
    PatcherConfig cfg;
    usize i = 0;
    while (i < text.size()) {
        usize nl = text.find('\n', i);
        if (nl == std::string::npos) nl = text.size();
        std::string line = trim(text.substr(i, nl - i));
        i = nl + 1;
        if (line.empty() || line[0] == '#') continue;
        cfg.manifestUrls.push_back(line);
    }
    return cfg;
}

std::string PatcherConfig::serialize() const {
    std::string out =
        "# uaRO patcher config. One downloads.list mirror URL per line, tried in order.\n";
    for (const std::string& u : manifestUrls) out += u + "\n";
    return out;
}

}  // namespace uaro
