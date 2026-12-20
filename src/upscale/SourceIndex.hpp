#pragma once
// The lazy upscale cache's expiry (S. 20.12): its results stay until their asset changes or the factor does. Each
// queued image names its asset (a source id: texture path, sprite frame of an appearance, ...); this index keeps
// source -> the cache key of its result. A source coming with another key (new pixels, or x2 <-> x4) hands back
// the old key to delete -- unless another source still uses it (the same pixels under two names).
#include <cstdio>
#include <string>
#include <unordered_map>

#include "core/Types.hpp"

namespace uaro::upscale {

class SourceIndex {
public:
    // The key to delete now, or 0.
    u64 replace(u64 src, u64 key) {
        if (!src || !key) return 0;
        auto [it, fresh] = bySrc_.try_emplace(src, key);
        if (fresh) {
            ++users_[key];
            dirty_ = true;
            return 0;
        }
        const u64 old = it->second;
        if (old == key) return 0;
        it->second = key;
        ++users_[key];
        dirty_ = true;
        auto u = users_.find(old);
        if (u == users_.end() || --u->second > 0) return 0;
        users_.erase(u);
        return old;
    }
    bool dirty() const { return dirty_; }

    // Binary: "UPIX" u32 count, then count x (u64 src, u64 key). Written to a .tmp first, then renamed.
    bool save(const std::string& path) {
        const std::string tmp = path + ".tmp";
        std::FILE* f = std::fopen(tmp.c_str(), "wb");
        if (!f) return false;
        const u32 n = static_cast<u32>(bySrc_.size());
        bool ok = std::fwrite("UPIX", 1, 4, f) == 4 && std::fwrite(&n, 4, 1, f) == 1;
        for (const auto& [s, k] : bySrc_) {
            if (!ok) break;
            const u64 rec[2] = {s, k};
            ok = std::fwrite(rec, 8, 2, f) == 2;
        }
        ok = std::fclose(f) == 0 && ok;
        if (!ok) {
            std::remove(tmp.c_str());
            return false;
        }
        std::remove(path.c_str());
        if (std::rename(tmp.c_str(), path.c_str()) != 0) return false;
        dirty_ = false;
        return true;
    }
    bool load(const std::string& path) {
        bySrc_.clear();
        users_.clear();
        std::FILE* f = std::fopen(path.c_str(), "rb");
        if (!f) return false;
        char magic[4] = {};
        u32 n = 0;
        bool ok = std::fread(magic, 1, 4, f) == 4 && std::string(magic, 4) == "UPIX" && std::fread(&n, 4, 1, f) == 1;
        for (u32 i = 0; ok && i < n; ++i) {
            u64 rec[2];
            ok = std::fread(rec, 8, 2, f) == 2;
            if (ok && rec[0] && rec[1] && bySrc_.emplace(rec[0], rec[1]).second) ++users_[rec[1]];
        }
        std::fclose(f);
        if (!ok) {  // damaged: start over (results are only not expired then, nothing is lost)
            bySrc_.clear();
            users_.clear();
        }
        dirty_ = false;
        return ok;
    }

private:
    std::unordered_map<u64, u64> bySrc_;  // source id -> key of its result
    std::unordered_map<u64, u32> users_;  // key -> sources using it
    bool dirty_ = false;
};

}  // namespace uaro::upscale
