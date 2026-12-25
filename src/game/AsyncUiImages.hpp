#pragma once
#include <chrono>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "core/Types.hpp"
#include "ui/UiSkin.hpp"

namespace uaro {

class Vfs;

// UI pictures (item / skill / status icons, item illustrations) read and decoded on a background thread, the textures
// made on the game thread (S. 17.12 «все загрузки вынесем из главного потока»): the first ask starts the load and
// gets null; the picture is there a few frames later.
namespace uiimg {
using Ticket = u64;
// The first of `paths` that reads and decodes (hi-res .webp / .png over each); `magenta` keys RO's magenta background;
// `volume` lights it as a solid thing (pictureVolume).
Ticket request(const Vfs& vfs, std::vector<std::string> paths, bool magenta, bool volume = false);
// Done: true, `out` the picture (left invalid when none of the paths had one). Still loading: false.
bool take(Ticket t, ui::UiImage& out);
void forget(Ticket t);  // not wanted any more
void cancelAll();       // the scene's exit: none pending, the one decoding waited for
inline double nowSec() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
}  // namespace uiimg

template <class K>
class AsyncUiImages {
public:
    // The picture for `k`, or null (none, or still loading). `paths()` gives the files to try, asked on the first use.
    template <class PathsFn>
    const ui::UiImage* get(const Vfs& vfs, const K& k, PathsFn&& paths, bool magenta, bool volume = false) {
        if (auto it = done_.find(k); it != done_.end()) {
            if (it->second.valid()) used_[k] = uiimg::nowSec();
            return it->second.valid() ? &it->second : nullptr;
        }
        auto lt = loading_.find(k);
        if (lt == loading_.end()) {
            std::vector<std::string> ps = paths();
            if (ps.empty()) {
                done_.emplace(k, ui::UiImage{});  // nothing to load: a negative entry
                return nullptr;
            }
            loading_.emplace(k, uiimg::request(vfs, std::move(ps), magenta, volume));
            return nullptr;
        }
        ui::UiImage img;
        if (!uiimg::take(lt->second, img)) return nullptr;
        loading_.erase(lt);
        ui::UiImage& slot = done_.emplace(k, std::move(img)).first->second;  // cached, a miss too
        if (slot.valid()) used_[k] = uiimg::nowSec();
        return slot.valid() ? &slot : nullptr;
    }
    // Warm cache F4 (S. 17.12): pictures not asked for `minIdle` s (an icon on screen is asked every frame) with
    // their idle seconds and sizes; freeing the ones idle at least `idleSec` (asked again: loaded again). Game thread.
    void idle(std::vector<std::pair<double, u64>>& out, double minIdle) const {
        const double now = uiimg::nowSec();
        for (const auto& [k, t] : used_)
            if (now - t >= minIdle)
                if (const auto it = done_.find(k); it != done_.end()) out.emplace_back(now - t, it->second.tex.bytes());
    }
    u64 idleBytes(double minIdle) const {
        std::vector<std::pair<double, u64>> v;
        idle(v, minIdle);
        u64 b = 0;
        for (const auto& [a, n] : v) b += n;
        return b;
    }
    u64 evictOlderThan(double idleSec, usize* count = nullptr) {
        const double now = uiimg::nowSec();
        u64 freed = 0;
        usize n = 0;
        for (auto it = used_.begin(); it != used_.end();) {
            if (now - it->second < idleSec) {
                ++it;
                continue;
            }
            if (const auto d = done_.find(it->first); d != done_.end()) {
                freed += d->second.tex.bytes();
                d->second.tex.destroy();  // bgfx frees it after the frames already submitted have rendered
                done_.erase(d);
                ++n;
            }
            it = used_.erase(it);
        }
        if (count) *count = n;
        return freed;
    }
    void clear() {
        for (auto& [k, img] : done_) img.tex.destroy();
        done_.clear();
        used_.clear();
        for (auto& [k, t] : loading_) uiimg::forget(t);
        loading_.clear();
    }

private:
    std::unordered_map<K, ui::UiImage> done_;
    std::unordered_map<K, uiimg::Ticket> loading_;
    std::unordered_map<K, double> used_;  // the pictures in done_ (not the misses): when last asked for
};

}  // namespace uaro
