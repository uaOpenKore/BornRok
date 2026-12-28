#include "world/MapLoader.hpp"
#include "world/ModelFoot.hpp"
#include "world/NeighborGround.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <map>

#include "core/Log.hpp"
#include "core/PrepStats.hpp"
#include "formats/ImageIO.hpp"

namespace uaro {

std::optional<MapData> MapLoader::load(Vfs& vfs, const std::string& mapName, bool healFiller, unsigned threads,
                                       const std::atomic<bool>* stop) {
    const auto stopped = [stop] { return stop && stop->load(std::memory_order_relaxed); };
    MapData m;
    m.name = mapName;
    // where a map's load goes (S. 21.12 «делай»: «the rest» was 70-85% of a prepare, not broken down)
    using Clock = std::chrono::steady_clock;
    auto tLap = Clock::now();
    const auto lap = [&tLap] {
        const auto now = Clock::now();
        const double ms = std::chrono::duration<double, std::milli>(now - tLap).count();
        tLap = now;
        return ms;
    };
    double msRsw = 0, msGnd = 0, msGat = 0, msRim = 0, msMesh = 0, msTexRead = 0, msTexDecode = 0, msRsmRead = 0,
           msRsmParse = 0;

    auto rswBytes = vfs.read("data/" + mapName + ".rsw");
    if (!rswBytes) {
        log::error("map: {}.rsw not found", mapName);
        return std::nullopt;
    }
    auto rsw = Rsw::parse(*rswBytes);
    if (!rsw) return std::nullopt;
    m.rsw = std::move(*rsw);
    {
        // Dark-map lift (S. live-QA, final: "верни на общий, просто +10% а не +25"):
        // authored-dark maps (sewb1 amb .2/dif .4) read brighter in the official client.
        // Lift BOTH terms 10% when the overall level is low; consumers clamp to 1, so
        // bright maps are untouched.
        RswLight& L = m.rsw.light();
        const float amb = (L.ambient[0] + L.ambient[1] + L.ambient[2]) / 3.0f;
        const float lum = amb + (L.diffuse[0] + L.diffuse[1] + L.diffuse[2]) / 3.0f;
        // Skip high-ambient interiors: prt_in is authored at amb ~0.87 with tiny diffuse
        // (lum 1.05) and the lift blew it out (S.: "в локациях _in очень ярко").
        if (lum < 1.2f && amb < 0.6f) {
            for (float& c : L.ambient) c *= 1.10f;
            for (float& c : L.diffuse) c *= 1.10f;
        }
    }

    msRsw = lap();
    auto gndBytes = vfs.read("data/" + m.rsw.gndFile());
    if (!gndBytes) {
        log::error("map: GND '{}' not found", m.rsw.gndFile());
        return std::nullopt;
    }
    auto gnd = Gnd::parse(*gndBytes);
    if (!gnd) return std::nullopt;
    if (const usize n = gnd->mendWhiteEdge()) log::info("map: {} white cells along the edge take the colour beside them", n);
    m.gnd = std::move(*gnd);
    msGnd = lap();

    // The GAT the client loads for a map is NOT chosen by the server or any table -- it is the filename
    // written inside this map's own .rsw header (m.rsw.gatFile()). The server sends only the map NAME; the
    // client opens data/<name>.rsw and follows the .gnd/.gat names it declares. If that GAT isn't in the
    // GRF the map has no collision data (can't walk) -- log the exact name so a content/server mismatch is
    // visible (S.: "сервер ссылается на неправильный гат, которого в клиенте нету").
    if (auto gatBytes = vfs.read("data/" + m.rsw.gatFile())) m.gat = Gat::parse(*gatBytes);
    else log::error("map '{}': GAT '{}' (named by {}.rsw) not found in GRF -- no collision map",
                    mapName, m.rsw.gatFile(), mapName);
    msGat = lap();

    if (healFiller) {
        m.rim = gnd_rim(m.gnd, m.gat ? &*m.gat : nullptr);  // before healing: it reads the filler's pictures
        // No more healing of the filler / open margin cells to the nearest ground (S. 19.12 «в горизонтальной плоскости
        // не нужно делать нашу генеративное заполнение», «с пирсов на море текстуры лезут»): it laid flat terraces of
        // the nearest ground over the sea by Alberta's piers and over cliff tops; the rim cut at a seam drops those
        // cells on a side with a neighbour anyway, the rest stay as the makers left them. heal_gnd_filler kept.
        (void)kOpenEdge;
        m.cubesLoaded = m.gnd.cubes();
        m.surfacesLoaded = m.gnd.surfaces().size();
        m.gndLoaded = std::make_shared<const Gnd>(m.gnd);
        log::info("map '{}': {} rim cells by the edge (rebuilt across the seam on a side with a neighbour)", mapName,
                  static_cast<usize>(std::count_if(m.rim.begin(), m.rim.end(), [](u8 r) { return r != 0; })));
    }
    msRim = lap();
    // Ground textures live under data/texture/. Read + decoded on the prepare's own thread budget (S. 21.12 «да»:
    // the decode was 300-1400 ms a map on one thread while the model textures already used several); the order of
    // m.textures stays the GND's. read/decode in the log = the threads' summed busy time, not wall time.
    const auto& texNames = m.gnd.textures();
    m.textures.assign(texNames.size(), std::nullopt);
    std::atomic<u64> nsRead{0}, nsDecode{0};
    {
        std::atomic<usize> next{0};
        const auto work = [&] {
            for (usize i; !stopped() && (i = next.fetch_add(1)) < texNames.size();) {
                // Prefer a hi-res .png sibling over the .bmp GND texture (S.); decodeImage sniffs the format.
                const std::string tpath = "data/texture/" + texNames[i];
                // Log WHERE each ground texture resolves (loose folder / which GRF / png override / MISSING) so a
                // content maker can tell if their override actually won (S.: "с какой грф он берёт или с папки").
                log::debug("map texture: {} <- {}", tpath, vfs.whence(tpath));  // per-texture diag -> debug
                const auto t0 = Clock::now();
                auto bytes = vfs.readPreferPng(tpath);
                const auto t1 = Clock::now();
                if (bytes) m.textures[i] = decodeImage(*bytes);  // BMP/PNG/TGA/JPG by magic
                const auto t2 = Clock::now();
                nsRead += static_cast<u64>(std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count());
                nsDecode += static_cast<u64>(std::chrono::duration_cast<std::chrono::nanoseconds>(t2 - t1).count());
            }
        };
        std::vector<std::thread> pool;
        prepstat::Stats* const ps = prepstat::t_cur;  // the helpers count for the same prepare
        for (unsigned t = 1; t < threads && t < texNames.size(); ++t)
            pool.emplace_back([&work, ps] { prepstat::onHelper(ps, work); });
        work();
        for (auto& t : pool) t.join();
    }
    msTexRead = static_cast<double>(nsRead.load()) / 1e6;
    msTexDecode = static_cast<double>(nsDecode.load()) / 1e6;
    const double msTexWall = lap();
    if (stopped()) return std::nullopt;

    // Models live under data/model/, deduplicated by filename.
    std::map<std::string, int> cache;
    m.placements.reserve(m.rsw.models().size());
    for (const auto& obj : m.rsw.models()) {
        int idx = -1;
        auto it = cache.find(obj.filename);
        if (it != cache.end()) {
            idx = it->second;
        } else {
            auto bytes = vfs.read("data/model/" + obj.filename);
            msRsmRead += lap();
            if (bytes) {
                auto rsm = Rsm::parse(*bytes);
                msRsmParse += lap();
                if (rsm) {
                    idx = static_cast<int>(m.rsmCache.size());
                    m.rsmCache.push_back(std::move(*rsm));
                } else {
                    // Parsed-but-rejected models silently vanished (fountains/banners/lamps not
                    // showing, #31); log which RSM the parser refused so it can be pinpointed.
                    log::warn("map {}: model '{}' failed to parse (RSM rejected)", mapName,
                              obj.filename);
                }
            } else {
                log::warn("map {}: model '{}' not found under data/model/", mapName, obj.filename);
            }
            cache.emplace(obj.filename, idx);
        }
        m.placements.emplace_back(obj, idx);
    }
    if (stopped()) return std::nullopt;
    lap();
    if (g_rockyCliffs) {  // after the models: the ground stays put under them
        auto corners = GroundMesh::rockyCorners(m.gnd, m.gat ? &*m.gat : nullptr, m.rsw.water().level, m.rsw.models());
        keepUnderModels(corners, m.gnd, m.placements, m.rsmCache);
        m.rocky = std::make_shared<const std::vector<u8>>(std::move(corners));
    }
    m.ground = GroundMesh::build(m.gnd, nullptr, m.rocky.get(), floating_map(mapName));
    msMesh = lap();

    log::info("map {}: ground {} verts, {} textures, {} placements ({} unique models)",
              mapName, m.ground.vertices.size(), m.textures.size(), m.placements.size(),
              m.rsmCache.size());
    log::info("map {}: load steps ms: rsw {:.0f}, gnd {:.0f}, gat {:.0f}, rim {:.0f}, ground mesh {:.0f}, ground textures "
              "read {:.0f} + decode {:.0f} ({:.0f} wall, {} thread(s)), models read {:.0f} + parse {:.0f}",
              mapName, msRsw, msGnd, msGat, msRim, msMesh, msTexRead, msTexDecode, msTexWall,
              std::min<usize>(std::max(1u, threads), std::max<usize>(1, texNames.size())), msRsmRead, msRsmParse);
    return m;
}

} // namespace uaro
