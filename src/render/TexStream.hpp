#pragma once
// A map texture uploaded in pieces over several frames. bgfx's Vulkan backend copies an upload through a scratch buffer
// made once, but one over 16 MB gets a buffer of its own, allocated and freed on the spot; an x4 ground tile is 22 MB,
// and with two of them in a frame the present took 40-130 ms (S. 25.12 log: 124 of 151 present freezes while the
// textures came in). The caller swaps the texture in once step() says it is complete.
#include <bgfx/bgfx.h>

#include <algorithm>
#include <memory>
#include <utility>
#include <vector>

#include "core/BcEncode.hpp"
#include "core/thread/FreeLater.hpp"
#include "render/TexCompress.hpp"

namespace uaro {

class TexStream {
public:
    static constexpr usize kPiece = 4u << 20;

    TexStream() = default;
    TexStream(const TexStream&) = delete;
    TexStream& operator=(const TexStream&) = delete;
    TexStream(TexStream&& o) noexcept { *this = std::move(o); }
    TexStream& operator=(TexStream&& o) noexcept {  // o is left idle
        if (this == &o) return *this;
        reset();
        data_ = std::move(o.data_);
        h_tex_ = std::exchange(o.h_tex_, bgfx::TextureHandle{bgfx::kInvalidHandle});
        flags_ = o.flags_, off_ = o.off_, row_ = o.row_, mip_ = o.mip_;
        w_ = o.w_, h_ = o.h_, fmt_ = o.fmt_, mips_ = o.mips_;
        active_ = std::exchange(o.active_, false);
        return *this;
    }
    ~TexStream() { reset(); }

    void begin(u16 w, u16 h, bool mips, u8 fmt, u64 flags, std::vector<u8>&& data) {
        reset();
        w_ = w, h_ = h, mips_ = mips, fmt_ = fmt, flags_ = flags;
        data_ = std::shared_ptr<std::vector<u8>>(new std::vector<u8>(std::move(data)), deleteVector<u8>);
        active_ = true;
    }
    bool active() const { return active_; }
    usize bytes() const { return data_ ? data_->size() : 0; }

    // Uploads up to `budget` bytes (always at least one piece) and takes them off it. True once the texture is whole,
    // or was refused: take() then gives it, or an invalid handle.
    bool step(u64& budget) {
        if (!active_) return true;
        if (!bgfx::isValid(h_tex_)) {
            const usize all = data_->size();
            if (all <= kPiece || !canPiece() || all != levelBytesAll()) {
                h_tex_ = bgfx::createTexture2D(w_, h_, mips_, 1, texFormatOf(fmt_), flags_, takeMemory(std::move(*data_)));
                spend(budget, all);
                return true;
            }
            h_tex_ = bgfx::createTexture2D(w_, h_, mips_, 1, texFormatOf(fmt_), flags_);
            if (!bgfx::isValid(h_tex_)) return true;
        }
        do {
            const Level l = level(mip_);
            const usize rows = std::min<usize>(std::max<usize>(1, kPiece / l.rowBytes), l.rows - row_);
            const usize n = rows * l.rowBytes;
            const u32 y = static_cast<u32>(row_) * l.rowPx;
            const u32 hPx = std::min<u32>(static_cast<u32>(rows) * l.rowPx, l.h - y);
            auto* keep = new std::shared_ptr<std::vector<u8>>(data_);  // until bgfx's render thread is through with it
            const bgfx::Memory* mem = bgfx::makeRef(
                data_->data() + off_, static_cast<u32>(n),
                [](void*, void* user) { delete static_cast<std::shared_ptr<std::vector<u8>>*>(user); }, keep);
            bgfx::updateTexture2D(h_tex_, 0, static_cast<u8>(mip_), 0, static_cast<u16>(y), static_cast<u16>(l.w),
                                  static_cast<u16>(hPx), mem);
            prof::countUpload(n);
            off_ += n;
            row_ += rows;
            spend(budget, n);
            if (row_ >= l.rows) {
                row_ = 0;
                if (!mips_ || (l.w <= 1 && l.h <= 1)) return true;
                ++mip_;
            }
        } while (budget > 0);
        return false;
    }

    bgfx::TextureHandle take() {
        const bgfx::TextureHandle h = h_tex_;
        h_tex_ = BGFX_INVALID_HANDLE;
        reset();
        return h;
    }
    void reset() {
        if (bgfx::isValid(h_tex_)) bgfx::destroy(h_tex_);
        h_tex_ = BGFX_INVALID_HANDLE;
        data_.reset();
        active_ = false;
        off_ = row_ = 0;
        mip_ = 0;
    }

private:
    struct Level {
        u32 w, h;        // px
        u32 rowPx;       // px a row of blocks holds: 4, or 1 without compression
        usize rows, rowBytes;
    };
    Level level(u32 mip) const {
        const u32 w = std::max<u32>(1, static_cast<u32>(w_) >> mip), h = std::max<u32>(1, static_cast<u32>(h_) >> mip);
        const auto f = static_cast<bc::Format>(fmt_);
        if (f == bc::Format::RGBA8) return {w, h, 1, h, static_cast<usize>(w) * 4};
        const usize block = f == bc::Format::BC1 ? 8 : 16;
        return {w, h, 4, (h + 3) / 4, static_cast<usize>((w + 3) / 4) * block};
    }
    usize levelBytesAll() const {
        usize n = 0;
        for (u32 m = 0;; ++m) {
            const Level l = level(m);
            n += l.rows * l.rowBytes;
            if (!mips_ || (l.w <= 1 && l.h <= 1)) return n;
        }
    }
    static bool canPiece() {  // the backends whose partial updates of compressed textures were read through
        const auto t = bgfx::getRendererType();
        return t == bgfx::RendererType::Vulkan || t == bgfx::RendererType::Direct3D11 ||
               t == bgfx::RendererType::Direct3D12;
    }
    static void spend(u64& budget, usize n) { budget = budget > n ? budget - n : 0; }

    std::shared_ptr<std::vector<u8>> data_;
    bgfx::TextureHandle h_tex_ = BGFX_INVALID_HANDLE;
    u64 flags_ = 0;
    usize off_ = 0, row_ = 0;
    u32 mip_ = 0;
    u16 w_ = 0, h_ = 0;
    u8 fmt_ = 0;
    bool mips_ = false, active_ = false;
};

}  // namespace uaro
