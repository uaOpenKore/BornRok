#include "game/OrigTextures.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <mutex>

#include "core/Log.hpp"
#include "formats/ImageIO.hpp"
#include "resource/Vfs.hpp"
#include "resource/Zip.hpp"

namespace uaro {
namespace {

std::mutex g_origMx;
std::shared_ptr<ZipArchive> g_orig;

bool flatColour(const Image& im) {
    for (usize i = 4; i + 3 < im.rgba.size(); i += 4)
        if (std::memcmp(&im.rgba[i], &im.rgba[0], 3) != 0) return false;
    return true;
}

bool anyAlpha(const Image& im) {
    for (usize i = 3; i < im.rgba.size(); i += 4)
        if (im.rgba[i] != 255) return true;
    return false;
}

}  // namespace

void setOriginalTextures(const std::string& path) {
    std::lock_guard<std::mutex> lk(g_origMx);
    g_orig.reset();
    if (path.empty()) return;
    auto z = std::make_shared<ZipArchive>();
    // (with or without the data/ root: the packs store texture/... like S.'s texture.zip)
    if (!z->open(path, [](const std::string& n) {
            return n.rfind("data/texture/", 0) == 0 || n.rfind("texture/", 0) == 0;
        })) {
        log::warn("textures: cannot open the original textures {}", path);
        return;
    }
    log::info("textures: original textures {} ({} files) -- alpha for the packs' opaque overrides", path,
              z->entries().size());
    g_orig = std::move(z);
}

std::optional<std::vector<u8>> readOriginalTexture(const std::string& vpath) {
    std::shared_ptr<ZipArchive> z;
    {
        std::lock_guard<std::mutex> lk(g_origMx);
        z = g_orig;
    }
    if (!z) return std::nullopt;
    auto b = z->read(vpath);
    if (!b && vpath.rfind("data/", 0) == 0) b = z->read(vpath.substr(5));
    return b;
}

bool restoreOverrideAlpha(Image& img, const std::string& vpath, const Vfs* vfs) {
    if (!img.valid() || hasTransparentPixels(img)) return false;
    std::optional<std::vector<u8>> raw;
    if (vfs) raw = vfs->readQuiet(vpath);
    std::optional<Image> orig;
    if (raw) orig = decodeImage(*raw);
    // the VFS gave the override itself back (no original there): the pack of originals
    if (!orig || !orig->valid() || (orig->width == img.width && orig->height == img.height && orig->rgba == img.rgba)) {
        orig.reset();
        std::shared_ptr<ZipArchive> z;
        {
            std::lock_guard<std::mutex> lk(g_origMx);
            z = g_orig;
        }
        if (z) {
            auto b = z->read(vpath);
            if (!b && vpath.rfind("data/", 0) == 0) b = z->read(vpath.substr(5));
            if (b) orig = decodeImage(*b);
        }
    }
    if (!orig || !orig->valid()) return false;
    keyAndDespillMagenta(*orig);
    // any alpha counts: fog2.tga is soft all over and nowhere quite clear, Einbroch's fog came as squares (S. 2027-01-01)
    if (anyAlpha(*orig)) {
        // bilinear, pixel centres on pixel centres
        const auto a = [&](int x, int y) {
            x = std::clamp(x, 0, static_cast<int>(orig->width) - 1), y = std::clamp(y, 0, static_cast<int>(orig->height) - 1);
            return static_cast<float>(orig->rgba[(static_cast<usize>(y) * orig->width + x) * 4 + 3]);
        };
        const float sx = static_cast<float>(orig->width) / img.width, sy = static_cast<float>(orig->height) / img.height;
        for (u32 y = 0; y < img.height; ++y)
            for (u32 x = 0; x < img.width; ++x) {
                const float fx = (x + 0.5f) * sx - 0.5f, fy = (y + 0.5f) * sy - 0.5f;
                const int x0 = static_cast<int>(std::floor(fx)), y0 = static_cast<int>(std::floor(fy));
                const float tx = fx - x0, ty = fy - y0;
                const float v = (a(x0, y0) * (1 - tx) + a(x0 + 1, y0) * tx) * (1 - ty) +
                                (a(x0, y0 + 1) * (1 - tx) + a(x0 + 1, y0 + 1) * tx) * ty;
                img.rgba[(static_cast<usize>(y) * img.width + x) * 4 + 3] = static_cast<u8>(std::lround(v));
            }
        return true;
    }
    if (flatColour(img) && !flatColour(*orig)) {
        img = std::move(*orig);
        return true;
    }
    return false;
}

}  // namespace uaro
