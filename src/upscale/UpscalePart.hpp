#pragma once
// An upscale stopped halfway (the location left, the game closed) kept in the cache, so the next run goes on from there
// (S. 26.12): a 1024 px texture at x4 takes minutes beside the game. Kept under a key of its own, gone once it is done.
#include <algorithm>
#include <optional>

#include "core/Types.hpp"
#include "resource/TexDiskCache.hpp"

namespace uaro::upscale {

struct Part {
    int factor = 1;       // the image being enlarged, against the source (1: the source itself)
    std::vector<u8> src;  // its pixels (empty at factor 1)
    int rows = 0;         // rows of it done
    std::vector<u8> out;  // the enlarged picture, w * factor * 2 wide; rows * 2 of its rows hold
    bool whole = false;   // `src` is the finished picture: nothing left to run
};

inline u64 partKey(u64 key) { return texcache::keyOf('H', reinterpret_cast<const u8*>(&key), sizeof key, 1); }

// w, h: the source image. The done rows only.
inline texcache::Entry packPart(Part&& p, int w, int h) {
    texcache::Entry e;
    e.w = static_cast<u16>(w);
    e.h = static_cast<u16>(h);
    e.fmt = static_cast<u8>(p.factor);
    e.keyed = p.whole ? ~u32{0} : static_cast<u32>(p.rows);
    e.chain = std::move(p.src);
    if (!p.whole) {
        p.out.resize(std::min(p.out.size(), static_cast<usize>(w) * p.factor * 2 * 4 * p.rows * 2));
        e.rgba = std::move(p.out);
    }
    return e;
}

// nullopt: not a part of a w x h image enlarged `scale` times (then from the start).
inline std::optional<Part> unpackPart(texcache::Entry&& e, int w, int h, int scale) {
    Part p;
    p.factor = e.fmt;
    p.whole = e.keyed == ~u32{0};
    if (e.w != w || e.h != h) return std::nullopt;
    if (p.factor < 1 || p.factor > 8 || (p.factor & (p.factor - 1)) != 0) return std::nullopt;
    if (p.whole ? p.factor != scale : p.factor >= scale) return std::nullopt;
    const usize fw = static_cast<usize>(w) * p.factor, fh = static_cast<usize>(h) * p.factor;
    if (e.chain.size() != (p.factor == 1 ? 0 : fw * fh * 4)) return std::nullopt;
    p.src = std::move(e.chain);
    if (p.whole) return e.rgba.empty() ? std::optional<Part>(std::move(p)) : std::nullopt;
    if (e.keyed > fh || e.rgba.size() != fw * 2 * 4 * e.keyed * 2) return std::nullopt;
    p.rows = static_cast<int>(e.keyed);
    p.out = std::move(e.rgba);
    return p;
}

}  // namespace uaro::upscale
