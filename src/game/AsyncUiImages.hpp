#pragma once
#include <string>
#include <unordered_map>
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
// The first of `paths` that reads and decodes (hi-res .webp / .png over each); `magenta` keys RO's magenta background.
Ticket request(const Vfs& vfs, std::vector<std::string> paths, bool magenta);
// Done: true, `out` the picture (left invalid when none of the paths had one). Still loading: false.
bool take(Ticket t, ui::UiImage& out);
void forget(Ticket t);  // not wanted any more
void cancelAll();       // the scene's exit: none pending, the one decoding waited for
}  // namespace uiimg

template <class K>
class AsyncUiImages {
public:
    // The picture for `k`, or null (none, or still loading). `paths()` gives the files to try, asked on the first use.
    template <class PathsFn>
    const ui::UiImage* get(const Vfs& vfs, const K& k, PathsFn&& paths, bool magenta) {
        if (auto it = done_.find(k); it != done_.end()) return it->second.valid() ? &it->second : nullptr;
        auto lt = loading_.find(k);
        if (lt == loading_.end()) {
            std::vector<std::string> ps = paths();
            if (ps.empty()) {
                done_.emplace(k, ui::UiImage{});  // nothing to load: a negative entry
                return nullptr;
            }
            loading_.emplace(k, uiimg::request(vfs, std::move(ps), magenta));
            return nullptr;
        }
        ui::UiImage img;
        if (!uiimg::take(lt->second, img)) return nullptr;
        loading_.erase(lt);
        ui::UiImage& slot = done_.emplace(k, std::move(img)).first->second;  // cached, a miss too
        return slot.valid() ? &slot : nullptr;
    }
    void clear() {
        for (auto& [k, img] : done_) img.tex.destroy();
        done_.clear();
        for (auto& [k, t] : loading_) uiimg::forget(t);
        loading_.clear();
    }

private:
    std::unordered_map<K, ui::UiImage> done_;
    std::unordered_map<K, uiimg::Ticket> loading_;
};

}  // namespace uaro
