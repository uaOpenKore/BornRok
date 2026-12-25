#include "formats/Gnd.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>

#include "core/Log.hpp"
#include "core/io/ByteBuffer.hpp"

namespace uaro {

std::optional<Gnd> Gnd::parse(const std::vector<u8>& bytes) {
    if (bytes.size() < 18) {
        log::error("GND: too small");
        return std::nullopt;
    }
    try {
        ByteReader r(bytes);
        char magic[4];
        r.read_bytes(magic, 4);
        if (std::memcmp(magic, "GRGN", 4) != 0) {
            log::error("GND: bad signature");
            return std::nullopt;
        }
        const u8 major = r.u8v();
        const u8 minor = r.u8v();
        const u16 version = static_cast<u16>(major) * 0x100 + minor;

        Gnd gnd;
        gnd.width_ = r.u32le();
        gnd.height_ = r.u32le();
        gnd.zoom_ = r.f32le();

        const u64 cells = static_cast<u64>(gnd.width_) * gnd.height_;
        if (cells == 0 || cells > 4'000'000ull) {
            log::error("GND: implausible dimensions {}x{}", gnd.width_, gnd.height_);
            return std::nullopt;
        }

        // Texture list.
        const u32 texCount = r.u32le();
        const u32 texNameLen = r.u32le();
        if (texCount > 65535 || texNameLen == 0 || texNameLen > 1024) {
            log::error("GND: implausible textures ({} x {})", texCount, texNameLen);
            return std::nullopt;
        }
        if (static_cast<u64>(texCount) * texNameLen > r.remaining()) throw std::out_of_range("GND textures");
        gnd.textures_.reserve(texCount);
        for (u32 i = 0; i < texCount; ++i) gnd.textures_.push_back(r.read_cstring(texNameLen));

        // Lightmaps (version >= 1.7): header + the pixel data, kept now so the ground
        // mesh can bake the baked shadows + coloured light into the vertex colours.
        if (version >= 0x107) {
            gnd.lightmapCount_ = r.i32le();
            gnd.lmW_ = r.i32le();
            gnd.lmH_ = r.i32le();
            r.i32le();  // cells-per-lightmap field (unused here)
            if (gnd.lightmapCount_ < 0 || gnd.lmW_ <= 0 || gnd.lmH_ <= 0 || gnd.lmW_ > 256 ||
                gnd.lmH_ > 256) {
                log::error("GND: implausible lightmap header");
                return std::nullopt;
            }
            const u64 lmBytes =
                static_cast<u64>(gnd.lightmapCount_) * gnd.lmW_ * gnd.lmH_ * 4;
            // A damaged count must not become an allocation of gigabytes (bad_alloc ends the game).
            if (lmBytes > r.remaining()) throw std::out_of_range("GND lightmaps");
            gnd.lightmap_.resize(static_cast<usize>(lmBytes));
            r.read_bytes(gnd.lightmap_.data(), static_cast<usize>(lmBytes));
        }

        // Surfaces (textured quads).
        const u32 surfaceCount = r.u32le();
        if (surfaceCount > 20'000'000u) {
            log::error("GND: implausible surface count {}", surfaceCount);
            return std::nullopt;
        }
        if (static_cast<u64>(surfaceCount) * 40 > r.remaining()) throw std::out_of_range("GND surfaces");
        gnd.surfaces_.reserve(surfaceCount);
        for (u32 i = 0; i < surfaceCount; ++i) {
            GndSurface s;
            for (int k = 0; k < 4; ++k) s.u[k] = r.f32le();
            for (int k = 0; k < 4; ++k) s.v[k] = r.f32le();
            s.textureId = r.read<i16>();
            s.lightmapId = r.read<i16>();
            r.read_bytes(s.color, 4);
            gnd.surfaces_.push_back(s);
        }

        // Cubes (per-cell ground geometry).
        gnd.cubes_.resize(cells);
        for (auto& c : gnd.cubes_) {
            for (int k = 0; k < 4; ++k) c.height[k] = r.f32le();
            c.tileUp = r.i32le();
            c.tileFront = r.i32le();
            c.tileRight = r.i32le();
        }
        return gnd;
    } catch (const std::out_of_range&) {
        log::error("GND: truncated/corrupt file");
        return std::nullopt;
    }
}

usize Gnd::mendWhiteEdge() {
    const int w = static_cast<int>(width_), h = static_cast<int>(height_);
    if (w < 3 || h < 3 || cubes_.size() != static_cast<usize>(w) * static_cast<usize>(h)) return 0;
    struct Tint { bool ground = false; int c[3] = {0, 0, 0}, least = 0, most = 0; };
    const auto tintOf = [&](i32 up) {
        Tint t;
        if (up < 0 || static_cast<usize>(up) >= surfaces_.size()) return t;
        t.ground = true;
        for (int k = 0; k < 3; ++k) t.c[k] = surfaces_[static_cast<usize>(up)].color[k];
        t.least = std::min({t.c[0], t.c[1], t.c[2]});
        t.most = std::max({t.c[0], t.c[1], t.c[2]});
        return t;
    };
    constexpr int kRun = 6, kWhite = 250, kPainted = 235, kNotBlack = 64, kStep = 40;
    usize changed = 0;
    for (int side = 0; side < 4; ++side) {  // y = 0, y = h - 1, x = 0, x = w - 1
        const bool rows = side < 2;
        const int length = rows ? w : h, in = side % 2 == 0 ? 1 : -1;
        const int edge = side % 2 == 0 ? 0 : (rows ? h : w) - 1;
        const auto up = [&](int i, int line) -> i32& {
            const int x = rows ? i : line, y = rows ? line : i;
            return cubes_[static_cast<usize>(y) * static_cast<usize>(w) + static_cast<usize>(x)].tileUp;
        };
        const auto leftWhite = [&](int i) {
            const Tint own = tintOf(up(i, edge)), next = tintOf(up(i, edge + in)), on = tintOf(up(i, edge + 2 * in));
            if (!own.ground || !next.ground || !on.ground) return false;
            if (own.least < kWhite || next.most > kPainted || next.most < kNotBlack) return false;
            for (int k = 0; k < 3; ++k)
                if (std::abs(on.c[k] - next.c[k]) > kStep) return false;
            return true;
        };
        for (int i = 0; i < length;) {
            int end = i;
            while (end < length && leftWhite(end)) ++end;
            if (end - i >= kRun)
                for (int k = i; k < end; ++k) {
                    GndSurface s = surfaces_[static_cast<usize>(up(k, edge))];  // a copy: other cells may share it
                    const GndSurface& from = surfaces_[static_cast<usize>(up(k, edge + in))];
                    std::copy(from.color, from.color + 3, s.color);
                    up(k, edge) = static_cast<i32>(surfaces_.size());
                    surfaces_.push_back(s);
                    ++changed;
                }
            i = std::max(end, i + 1);
        }
    }
    return changed;
}

} // namespace uaro
