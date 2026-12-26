// The statistics window (S. 26.12, Ctrl+S): what the game takes of the computer -- processor, video card, memory by what
// holds it, the disk caches, the network -- in more detail than the counter in the corner. In English like the counter.
#include "app/Application.hpp"
#include "core/SysMem.hpp"
#include "game/CharacterActor.hpp"
#include "game/GameScene.hpp"
#include "net/Socket.hpp"
#include "render/BgfxCompat.hpp"
#include "render/SharedTextures.hpp"
#include "render/Texture.hpp"
#include "resource/TexDiskCache.hpp"
#include "upscale/Upscaler.hpp"

#include <algorithm>
#include <cstdarg>
#include <cstdio>

namespace uaro {

namespace {
#if defined(__GNUC__)
__attribute__((format(printf, 1, 2)))
#endif
std::string fmt(const char* f, ...) {
    char b[160];
    va_list a;
    va_start(a, f);
    std::vsnprintf(b, sizeof b, f, a);
    va_end(a);
    return b;
}
std::string size(double bytes) {
    if (bytes < 0.0) return "?";
    const double mb = bytes / 1048576.0;
    return mb >= 1000.0 ? fmt("%.2f GB", mb / 1024.0) : mb >= 9.95 ? fmt("%.0f MB", mb) : fmt("%.1f MB", mb);
}
std::string pct(double share) { return share < 0.0 ? std::string("?") : fmt("%.0f%%", share * 100.0); }
}  // namespace

void GameScene::gatherStats(Application& app) {
    const Application::PerfNow& now = app.perfNow();
    statsRows_.clear();
    const auto head = [&](std::string label, std::string value = {}) {
        statsRows_.push_back({std::move(label), std::move(value), -1.0f, 0});
    };
    const auto line = [&](std::string label, std::string value, double fill = -1.0) {
        statsRows_.push_back({std::move(label), std::move(value), static_cast<float>(fill), 1});
    };
    const auto part = [&](std::string label, std::string value) {
        statsRows_.push_back({std::move(label), std::move(value), -1.0f, 2});
    };
    const bgfx::Stats* st = bgfx::getStats();

    head("Frames", fmt("%.0f a second, %d late", now.fps, now.late));
    line("Game thread, a frame", fmt("%.1f ms, longest %.1f", now.workMs, now.workMaxMs));
    if (st) {
        u32 tris = 0;
        for (int t = 0; t < bgfx::Topology::Count; ++t)
            if (t == bgfx::Topology::TriList || t == bgfx::Topology::TriStrip) tris += st->numPrims[t];
        line("Draw calls / triangles", fmt("%u / %u k", st->numDraw, tris / 1000u));
    }

    head("Processor", now.cpuTemp >= 0.0 ? fmt("%.0f\xC2\xB0" "C", now.cpuTemp) : std::string());
    if (now.cpu >= 0.0)
        line("The game", fmt("%.0f%%, %.1f of %u threads", now.cpu * 100.0, now.cpu * now.cores, now.cores), now.cpu);
    if (now.cpuAll >= 0.0) line("The whole computer", pct(now.cpuAll), now.cpuAll);

    head("Video card", now.gpuTemp >= 0.0 ? fmt("%.0f\xC2\xB0" "C", now.gpuTemp) : std::string());
    if (now.gpuGame >= 0.0) {
        const double all = std::min(1.0, now.gpuGame + now.gpuUpscale);
        line("The game", pct(all), all);
        part("drawing", fmt("%s, %.1f ms a frame", pct(now.gpuGame).c_str(), now.gpuFrameMs));
        if (upscale::available()) part("upscale", fmt("%s, %.0f tiles a second", pct(now.gpuUpscale).c_str(), now.tiles));
    }

    // --- video memory: what the driver holds for the game, then ours by what it is for
    const double tex = st ? static_cast<double>(std::max<i64>(0, bgfxc::textureMemory(*st))) : 0.0;
    const double targets = st ? static_cast<double>(std::max<i64>(0, bgfxc::renderTargetMemory(*st))) : 0.0;
    const double held = std::max(now.vramMb * 1048576.0, tex + targets);
    const double budget = st && st->gpuMemoryMax > 0 ? static_cast<double>(st->gpuMemoryMax) : 0.0;
    const shared_tex::Stats maps = shared_tex::stats();
    head("Video memory");
    line("Taken by the game", budget > 0.0 ? size(held) + " of " + size(budget) : size(held), budget > 0.0 ? held / budget : -1.0);
    if (budget > 0.0) line("Limit in Settings", fmt("%d%%, ", app.maxVramPct()) + size(budget * app.maxVramPct() / 100.0));
    const double sprites = static_cast<double>(CharacterActor::cacheBytes());
    const double other = std::max(0.0, static_cast<double>(g_textureClassBytes.load()) - sprites);
    const double mapUsed = static_cast<double>(maps.bytes - std::min(maps.bytes, maps.freeBytes));
    part(fmt("textures of the maps (%u)", static_cast<unsigned>(maps.textures - maps.freeTextures)), size(mapUsed));
    part(fmt("kept from maps left (%u)", static_cast<unsigned>(maps.freeTextures)), size(static_cast<double>(maps.freeBytes)));
    part("sprites", size(sprites));
    part("interface, icons, effects", size(other));
    if (const double rest = tex - static_cast<double>(maps.bytes) - sprites - other; rest > 1048576.0)
        part("lightmaps and other textures", size(rest));
    part("the picture's own buffers", size(targets));
    if (const double rest = held - tex - targets; rest > 1048576.0) part("models, ground, the driver's reserve", size(rest));

    // --- memory
    const MemInfo mem = readMemInfo();
    const double total = mem.totalKb > 0 ? static_cast<double>(mem.totalKb) * 1024.0 : 0.0;
    const double ram = static_cast<double>(now.ram);
    head("Memory");
    line("Taken by the game", total > 0.0 ? size(ram) + " of " + size(total) : size(ram), total > 0.0 ? ram / total : -1.0);
    if (now.ramResident >= 0) line("of it in RAM right now", size(static_cast<double>(now.ramResident)));
    if (total > 0.0) line("Limit in Settings", fmt("%d%%, ", app.maxRamPct()) + size(total * app.maxRamPct() / 100.0));
    if (mem.availKb >= 0) line("Free on the computer", size(static_cast<double>(mem.availKb) * 1024.0));
    const double mapNow = renderer_.ready() ? static_cast<double>(renderer_.cpuBytes()) : 0.0;
    double beside = 0.0;
    for (const StandbyMap& sm : standby_)
        if (sm.r) beside += static_cast<double>(sm.r->cpuBytes());
    const double sounds = static_cast<double>(app.audio().sfxBytes());
    const double waiting = upscale::available() ? static_cast<double>(upscale::Service::get().heldBytes()) : 0.0;
    part("this map", size(mapNow));
    part(fmt("other maps loaded (%u)", static_cast<unsigned>(standby_.size())), size(beside));
    part("sounds", size(sounds));
    if (waiting > 0.0) part("upscaled pictures on their way", size(waiting));
    // integrated graphics: the video memory is a part of this one
    part("the rest, incl. video memory if shared", size(std::max(0.0, ram - mapNow - beside - sounds - waiting)));

    // --- disk
    const auto store = [&](const char* label, const texcache::Store& s) {
        const double lim = static_cast<double>(s.limit());
        line(label, size(static_cast<double>(s.bytes())) + (lim > 0.0 ? " of " + size(lim) : std::string()),
             lim > 0.0 ? static_cast<double>(s.bytes()) / lim : -1.0);
    };
    head("Kept on the disk");
    if (texcache::global().isOpen()) store("Textures and reliefs", texcache::global());
    if (upscale::available()) {
        upscale::Service& up = upscale::Service::get();
        store("Upscaled pictures", up.store());
        if (up.enabled())
            line("Upscale queue", fmt("%u, from past maps %u", static_cast<unsigned>(up.pending()),
                                      static_cast<unsigned>(up.historyPending())));
    }

    head("Network", net::g_netPingMs.load() >= 0 ? fmt("ping %d ms", net::g_netPingMs.load()) : std::string());
    if (now.netDown >= 0.0) line("Down / up", fmt("%.1f / %.1f KB/s", now.netDown, now.netUp));
    line("This session", size(static_cast<double>(now.netRx)) + " / " + size(static_cast<double>(now.netTx)));
}

}  // namespace uaro
