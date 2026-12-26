#include "upscale/Upscaler.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <map>
#include <mutex>
#include <set>
#include <thread>
#include <unordered_map>
#include <unordered_set>

#include "core/FrameProf.hpp"
#include "core/Log.hpp"
#include "core/SysMem.hpp"
#include "core/thread/ThreadRole.hpp"
#include "upscale/SourceIndex.hpp"
#include "upscale/UpscalePart.hpp"

#if defined(CLIENT_WITH_UPSCALE)
#if defined(UARO_UPSCALE_NCNN)  // ncnn Vulkan (Windows x64 / Linux / macOS); Windows ARM64 = DirectML alone (S. 22.12)
#include <gpu.h>
#include <net.h>
#endif
#if defined(_WIN32) || defined(UARO_UPSCALE_ORT_TEST)
// DirectML through ONNX Runtime (S. 21.12: 4.5-4.9 ms a 64 px tile on a 780M against ~13-14 ms on ncnn Vulkan):
// onnxruntime.dll is loaded at run time from ml/ beside the exe, so a build without those files still runs (ncnn).
// (UARO_UPSCALE_ORT_TEST: the same code on Linux with libonnxruntime.so on the CPU -- the tests' check of the tiling)
#define UARO_UPSCALE_DML 1
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif
#include <cstring>
#include <filesystem>
#include <fstream>
#include "onnxruntime_c_api.h"
#endif
#endif

namespace uaro::upscale {

namespace {
constexpr int kNet = 2;  // the net's own factor (x4 = two passes)
using Clock = std::chrono::steady_clock;

double msSince(Clock::time_point t) {
    return std::chrono::duration<double, std::milli>(Clock::now() - t).count();
}

// The room the machine must have (S. 20.12): system CPU under 80 %, our GPU load under 80 %; video memory under
// 90 % of its limit (mine: 8k textures would push the neighbour maps out).
constexpr double kCpuMax = 0.80;  // S. 20.12: was 60 %, raised to 80 % the same day
constexpr float kGpuMax = 0.80f;  // S. 20.12: was 50 %, raised to 80 % the same day

// The system CPU share, sampled at most every 0.5 s (a shorter interval is all noise).
class CpuMeter {
public:
    double busy() {
        const auto now = Clock::now();
        if (last_.total == 0) {
            last_ = readSystemCpuTimes();
            at_ = now;
            return value_;
        }
        if (now - at_ < std::chrono::milliseconds(500)) return value_;
        const SysCpuTimes cur = readSystemCpuTimes();
        const double b = cpuBusyShare(last_, cur);
        if (b >= 0.0) value_ = b;
        last_ = cur;
        at_ = now;
        return value_;
    }

private:
    SysCpuTimes last_;
    Clock::time_point at_{};
    double value_ = 0.0;
};

// Bilinear x2 of the alpha channel (the network only sees RGB, as in waifu2x-ncnn-vulkan).
void alphaX2(const u8* src, int w, int h, std::vector<u8>& out) {
    const int ow = w * kNet, oh = h * kNet;
    for (int y = 0; y < oh; ++y) {
        const float fy = std::clamp((y + 0.5f) / kNet - 0.5f, 0.0f, static_cast<float>(h - 1));
        const int y0 = static_cast<int>(fy), y1 = std::min(y0 + 1, h - 1);
        const float ty = fy - y0;
        for (int x = 0; x < ow; ++x) {
            const float fx = std::clamp((x + 0.5f) / kNet - 0.5f, 0.0f, static_cast<float>(w - 1));
            const int x0 = static_cast<int>(fx), x1 = std::min(x0 + 1, w - 1);
            const float tx = fx - x0;
            auto a = [&](int xx, int yy) { return static_cast<float>(src[(static_cast<usize>(yy) * w + xx) * 4 + 3]); };
            const float v = (a(x0, y0) * (1 - tx) + a(x1, y0) * tx) * (1 - ty) + (a(x0, y1) * (1 - tx) + a(x1, y1) * tx) * ty;
            out[(static_cast<usize>(y) * ow + x) * 4 + 3] = static_cast<u8>(std::clamp(v + 0.5f, 0.0f, 255.0f));
        }
    }
}

#if defined(CLIENT_WITH_UPSCALE)
#if defined(UARO_UPSCALE_NCNN)
// The engine lives on one thread (the service's): ncnn::Net with its own Vulkan device.
struct Engine {
    ncnn::Net net;
    std::vector<unsigned char> weights;  // the model's weights joined from the embedded parts (kept while the net lives)
    bool ok = false;
};
Engine* g_engine = nullptr;
bool g_gpuInstance = false;
#endif
#if defined(UARO_UPSCALE_DML)
// The DirectML engine: two static models, a 96 px and a 64 px tile + the 18 px the net crops per side (132 / 100 in).
// The game's frame leaves ~8 ms of GPU a frame on a 780M (S. 21.12): a 96 tile took 16-20 ms there, so the tile
// steps down to 64 while tiles run long, like ncnn's (adaptTile), and back up to 96 when they are short.
constexpr int kDmlTiles[2] = {96, 64};
// OrtDmlApi's first entries (dml_provider_factory.h needs DirectML.h / d3d12.h; only these two are called)
struct DmlDeviceOptions {
    std::uint32_t preference;  // OrtDmlPerformancePreference: 1 HighPerformance
    std::uint32_t filter;      // OrtDmlDeviceFilter: 1 Gpu
};
struct DmlApiHead {
    OrtStatus*(ORT_API_CALL* appendDml)(OrtSessionOptions*, int device_id);
    void* appendDml1;
    void* createGpuAllocation;
    void* freeGpuAllocation;
    void* getD3d12Resource;
    OrtStatus*(ORT_API_CALL* appendDml2)(OrtSessionOptions*, DmlDeviceOptions*);
};
struct Dml {
    void* lib = nullptr;
    const OrtApi* api = nullptr;
    OrtEnv* env = nullptr;
    struct Net {
        int tile = 0;
        OrtSession* sess = nullptr;
        std::vector<float> in, out;  // 1x3x(tile+36)^2 -> 1x3x(2*tile)^2
    } net[2];
    OrtMemoryInfo* mem = nullptr;
    std::string version;
};
Dml* g_dml = nullptr;

#if defined(_WIN32)
std::wstring widen(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<usize>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}
constexpr const char* kOrtLib = "onnxruntime.dll";
void* openLib(const std::string& path) {  // its own folder first: onnxruntime.dll finds DirectML.dll beside itself
    return reinterpret_cast<void*>(LoadLibraryExW(widen(path).c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH));
}
void* libSym(void* lib, const char* name) {
    return reinterpret_cast<void*>(GetProcAddress(reinterpret_cast<HMODULE>(lib), name));
}
std::string libError() { return std::to_string(GetLastError()); }
#else
std::string widen(const std::string& s) { return s; }
constexpr const char* kOrtLib = "libonnxruntime.so";
void* openLib(const std::string& path) { return dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL); }
void* libSym(void* lib, const char* name) { return dlsym(lib, name); }
std::string libError() { const char* e = dlerror(); return e ? e : "?"; }
#endif

void freeDml() {
    if (!g_dml) return;
    if (g_dml->api) {
        for (auto& n : g_dml->net)
            if (n.sess) g_dml->api->ReleaseSession(n.sess);
        if (g_dml->mem) g_dml->api->ReleaseMemoryInfo(g_dml->mem);
        if (g_dml->env) g_dml->api->ReleaseEnv(g_dml->env);
    }
    delete g_dml;  // the library stays loaded (its threads may still unwind)
    g_dml = nullptr;
}

// One tile through a session: n.in -> n.out
bool runDml(Dml::Net& n, std::string* why = nullptr) {
    const OrtApi* api = g_dml->api;
    const int64_t side = n.tile + 36;
    const int64_t shape[4] = {1, 3, side, side};
    OrtValue* in = nullptr;
    OrtValue* out = nullptr;
    auto failed = [&](OrtStatus* st) {
        if (!st) return false;
        if (why) *why = api->GetErrorMessage(st);
        api->ReleaseStatus(st);
        return true;
    };
    const char* inName = "Input1";
    const char* outName = "Eltwise4";
    bool ok = !failed(api->CreateTensorWithDataAsOrtValue(g_dml->mem, n.in.data(), n.in.size() * sizeof(float),
                                                          shape, 4, ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &in)) &&
              !failed(api->Run(n.sess, nullptr, &inName, &in, 1, &outName, 1, &out));
    if (ok) {
        float* p = nullptr;
        ok = !failed(api->GetTensorMutableData(out, reinterpret_cast<void**>(&p))) && p;
        if (ok) std::memcpy(n.out.data(), p, n.out.size() * sizeof(float));
    }
    if (out) api->ReleaseValue(out);
    if (in) api->ReleaseValue(in);
    return ok;
}

#if defined(_WIN32) && defined(UARO_UPSCALE_ML_TAG)
// The exe's RCDATA (upscale_ml.rc, made by CMake) written out to dir, each file only when it differs from what the exe
// carries (a newer exe brings a new tag = a new folder; an older client's files are left alone)
constexpr int kResOrt = 7001, kResDml = 7002, kResModel = 7003, kResModel64 = 7004;
std::filesystem::path utf8Path(const std::string& s) { return std::filesystem::path(widen(s)); }  // (u8path: deprecated)
bool writeOutResources(const std::string& dir, std::string& why) {
    std::error_code ec;
    std::filesystem::create_directories(utf8Path(dir), ec);
    const struct { int id; const char* name; } files[] = {
        {kResOrt, "onnxruntime.dll"}, {kResDml, "DirectML.dll"}, {kResModel, "cunet_noise3_x2_132.onnx"},
        {kResModel64, "cunet_noise3_x2_100.onnx"}};
    for (const auto& f : files) {
        HRSRC r = FindResourceW(nullptr, MAKEINTRESOURCEW(f.id), MAKEINTRESOURCEW(10));  // RT_RCDATA
        HGLOBAL g = r ? LoadResource(nullptr, r) : nullptr;
        const char* data = g ? static_cast<const char*>(LockResource(g)) : nullptr;
        const usize size = r ? SizeofResource(nullptr, r) : 0;
        if (!data || size == 0) {
            why = std::string("the exe carries no ") + f.name;
            return false;
        }
        const auto path = utf8Path(dir + f.name);
        bool same = false;
        if (std::filesystem::file_size(path, ec) == size && !ec) {
            std::ifstream in(path, std::ios::binary);
            std::vector<char> have(size);
            same = in.read(have.data(), static_cast<std::streamsize>(size)) && std::memcmp(have.data(), data, size) == 0;
        }
        if (same) continue;
        const auto tmp = utf8Path(dir + f.name + ".part");
        {
            std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
            out.write(data, static_cast<std::streamsize>(size));
            if (!out) {
                why = std::string("could not write ") + f.name;
                return false;
            }
        }
        std::filesystem::rename(tmp, path, ec);  // in use by another window: that one is the same file anyway
        if (ec) {
            std::filesystem::remove(tmp, ec);
            if (!std::filesystem::exists(path)) {
                why = std::string("could not place ") + f.name;
                return false;
            }
        }
        log::info("upscale: {} written out ({:.1f} MB)", f.name, size / 1048576.0);
    }
    return true;
}
#endif

bool initDml(std::string& why, std::string& device) {
    std::string dir = g_runtimeDir;
    if (!dir.empty() && dir.back() != '/' && dir.back() != '\\') dir += '/';
#if defined(_WIN32) && defined(UARO_UPSCALE_ML_TAG)
    dir += "cache/ml/" UARO_UPSCALE_ML_TAG "/";
    if (!writeOutResources(dir, why)) return false;
#elif defined(UARO_UPSCALE_ORT_TEST)
    dir += "ml/";
#else
    why = "built without the DirectML runtime";
    (void)device;
    return false;
#endif
    auto* d = new Dml;
    g_dml = d;
    d->lib = openLib(dir + kOrtLib);
    if (!d->lib) {
        why = std::string("could not load ") + kOrtLib + " (" + libError() + ")";
        freeDml();
        return false;
    }
    using GetBase = const OrtApiBase*(ORT_API_CALL*)();
    const auto base = reinterpret_cast<GetBase>(libSym(d->lib, "OrtGetApiBase"));
    d->api = base && base() ? base()->GetApi(ORT_API_VERSION) : nullptr;
    if (base && base()) d->version = base()->GetVersionString();
    if (!d->api) {
        why = std::string("onnxruntime.dll ") + (base && base() ? base()->GetVersionString() : "?") +
              " does not offer API " + std::to_string(ORT_API_VERSION);
        freeDml();
        return false;
    }
    const OrtApi* api = d->api;
    auto failed = [&](OrtStatus* st, const char* what) {
        if (!st) return false;
        why = std::string(what) + ": " + api->GetErrorMessage(st);
        api->ReleaseStatus(st);
        return true;
    };
    OrtSessionOptions* so = nullptr;
    const DmlApiHead* dml = nullptr;
    bool ok = !failed(api->CreateEnv(ORT_LOGGING_LEVEL_WARNING, "BornRok", &d->env), "env") &&
              !failed(api->CreateSessionOptions(&so), "options") &&
              !failed(api->DisableMemPattern(so), "mem pattern") &&  // DirectML needs both of these
              !failed(api->SetSessionExecutionMode(so, ORT_SEQUENTIAL), "sequential") &&
              !failed(api->SetSessionGraphOptimizationLevel(so, ORT_ENABLE_ALL), "optimise") &&
              !failed(api->SetIntraOpNumThreads(so, 1), "threads");
    if (ok) {
        OrtStatus* st = api->GetExecutionProviderApi("DML", ORT_API_VERSION, reinterpret_cast<const void**>(&dml));
#if defined(UARO_UPSCALE_ORT_TEST)
        if (st) api->ReleaseStatus(st), dml = nullptr;
#else
        ok = !failed(st, "DirectML provider");
#endif
    }
    if (ok && dml) {
        DmlDeviceOptions opt{1, 1};  // the high-performance GPU (a discrete one before the integrated)
        OrtStatus* st = dml->appendDml2 ? dml->appendDml2(so, &opt) : dml->appendDml(so, 0);
        if (st && dml->appendDml) {
            api->ReleaseStatus(st);
            st = dml->appendDml(so, 0);
        }
        ok = !failed(st, "DirectML device");
    } else if (ok) {
#if defined(UARO_UPSCALE_ORT_TEST)
        log::info("upscale: (test) no DirectML provider -- ONNX Runtime on the CPU");
#else
        why = "no DirectML provider in onnxruntime.dll";
        ok = false;
#endif
    }
    for (int k = 0; k < 2 && ok; ++k) {
        auto& n = d->net[k];
        n.tile = kDmlTiles[k];
        const std::string file = "cunet_noise3_x2_" + std::to_string(n.tile + 36) + ".onnx";
        ok = !failed(api->CreateSession(d->env, widen(dir + file).c_str(), so, &n.sess), "model");
        n.in.assign(static_cast<usize>(3) * (n.tile + 36) * (n.tile + 36), 0.5f);
        n.out.assign(static_cast<usize>(3) * n.tile * 2 * n.tile * 2, 0.0f);
    }
    if (so) api->ReleaseSessionOptions(so);
    if (ok) ok = !failed(api->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &d->mem), "memory info");
    if (!ok) {
        freeDml();
        return false;
    }
    // the first runs compile the graph for the GPU: done here, timed
    const auto t0 = std::chrono::steady_clock::now();
    std::string runWhy;
    for (int i = 0; i < 6 && ok; ++i) ok = runDml(d->net[i & 1], &runWhy);
    if (!ok) {
        why = "first run: " + runWhy;
        freeDml();
        return false;
    }
    device = "DirectML, onnxruntime " + d->version;
    log::info("upscale: DirectML ready in {:.0f} ms (3 warm-up tiles each of {} and {} px)",
              std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(), kDmlTiles[0],
              kDmlTiles[1]);
    return true;
}
#endif
constexpr int kTile = 96;     // source pixels per tile side: short GPU bursts (780M: ~16 ms each, 128 was ~30 ms and showed
                              // as 30-110 ms present waits in S.'s 20.12 log), same throughput; the gate is asked between them
constexpr int kPad = 18;      // context around a tile: waifu2x cunet x2 crops 18 px per side itself
constexpr int kTileMin = 64;      // smallest side: at 32 the 18 px padding made 4.5x the work (2.4x at 64), and a
                                  // tile timed long mostly waits behind the game's frame anyway (S. 20.12 log: 32 px,
                                  // 3.8 Mpx in 1228 s of work)
// A tile longer than half the frame time the fps cap allows (at most 20 ms) -> smaller tiles, as a frame waits for it;
// shorter than 0.4 of that -> larger again. 30 fps: 16.7 / 6.7 ms; 60 fps: 8.3 / 3.3 ms (S.'s 60 fps log 20.12:
// 96 px tiles of ~16 ms held frames to 30 ms).
constexpr double kTileSlowMaxMs = 20.0;
#endif
}  // namespace

// The model, baked in by tools/gen_upscale_model.py: waifu2x cunet, denoise 3, x2 -- what S. made the HD packs with
// (sprite_to_hd.ps1 / texture_to_hd.ps1: waifu2x-ncnn-vulkan -m models-cunet -n 3), so the client's x2 looks like them.
#if defined(UARO_UPSCALE_NCNN)
extern const unsigned char kModelParam[];
extern const unsigned char* const kModelBinParts[];
extern const std::size_t* const kModelBinPartSizes[];
extern const std::size_t kModelBinPartCount;
#endif

Load& load() {
    static Load l;
    return l;
}

bool available() {
#if defined(CLIENT_WITH_UPSCALE)
    return true;
#else
    return false;
#endif
}

const char* engineName() {
#if defined(UARO_UPSCALE_DML)
    if (g_dml) return "DirectML";
#endif
#if defined(UARO_UPSCALE_NCNN)
    return "ncnn Vulkan";
#else
    return "none";
#endif
}

bool initEngine(std::string& why, std::string& device) {
#if defined(CLIENT_WITH_UPSCALE)
#if !defined(UARO_UPSCALE_NCNN)
    // DirectML is the only engine here (Windows ARM64): whatever the backend setting says
    if (g_dml) return true;
    return initDml(why, device);
#else
    if (g_engine && g_engine->ok) return true;
#if defined(UARO_UPSCALE_DML)
    if (g_dml) return true;
    if (g_backend.load() != 1) {  // Auto or DirectML: DirectML first, ncnn Vulkan when it is not there
        std::string dmlWhy;
        if (initDml(dmlWhy, device)) return true;
        log::info("upscale: DirectML not used ({}) -- ncnn Vulkan instead", dmlWhy);
    }
#endif
    if (!g_gpuInstance) {
        if (ncnn::create_gpu_instance() != 0) {
            why = "no Vulkan instance";
            return false;
        }
        g_gpuInstance = true;
    }
    const int n = ncnn::get_gpu_count();
    if (n <= 0) {
        why = "no Vulkan device";
        return false;
    }
    // The default device is ncnn's pick (a discrete GPU before an integrated one, never a CPU implementation)
    const int gpu = ncnn::get_default_gpu_index();
    const ncnn::GpuInfo& info = ncnn::get_gpu_info(gpu);
    device = info.device_name();
    // a CPU implementation (lavapipe / SwiftShader): hours per 8k texture (UARO_UPSCALE_ALLOW_CPU=1: tests)
    if (info.type() == 3 && !std::getenv("UARO_UPSCALE_ALLOW_CPU")) {
        why = "the only Vulkan device is a CPU implementation (" + device + ")";
        return false;
    }
    auto* e = new Engine;
    e->net.opt.use_vulkan_compute = true;
    e->net.opt.use_fp16_packed = true;
    e->net.opt.use_fp16_storage = true;
    e->net.opt.use_fp16_arithmetic = false;
    e->net.opt.num_threads = 1;  // the CPU side (upload, download) stays on this one thread
    e->net.set_vulkan_device(gpu);
    for (std::size_t i = 0; i < kModelBinPartCount; ++i)
        e->weights.insert(e->weights.end(), kModelBinParts[i], kModelBinParts[i] + *kModelBinPartSizes[i]);
    if (e->net.load_param_mem(reinterpret_cast<const char*>(kModelParam)) != 0 ||
        static_cast<std::size_t>(e->net.load_model(e->weights.data())) != e->weights.size()) {
        delete e;
        why = "the model did not load";
        return false;
    }
    e->ok = true;
    g_engine = e;
    return true;
#endif  // UARO_UPSCALE_NCNN
#else
    why = "built without ncnn";
    device.clear();
    return false;
#endif
}

void shutdownEngine() {
#if defined(CLIENT_WITH_UPSCALE)
#if defined(UARO_UPSCALE_DML)
    freeDml();
#endif
#if defined(UARO_UPSCALE_NCNN)
    delete g_engine;
    g_engine = nullptr;
    if (g_gpuInstance) ncnn::destroy_gpu_instance();
    g_gpuInstance = false;
#endif
#endif
}

#if defined(CLIENT_WITH_UPSCALE)
// Tile side now: from kTile down to kTileMin while tiles run long (the GPU is shared with the game), back up when short.
static std::atomic<int> g_tile{kTile};
static void adaptTile(double ms) {
    load().tilesUs.fetch_add(static_cast<u64>(ms * 1000.0), std::memory_order_relaxed);
    const int t = g_tile.load(std::memory_order_relaxed);
    int n = t;
    // a tile should fit in the GPU time a frame leaves free (S. 20.12), else in half the frame
    const float freeMs = load().gpuFreeMs.load(std::memory_order_relaxed);
    const double slow = load().minimized.load(std::memory_order_relaxed)  // minimized: nothing waits for a frame
                            ? kTileSlowMaxMs
                            : std::clamp(freeMs >= 0.0f ? 0.8 * freeMs : 0.5 * load().frameMs.load(std::memory_order_relaxed),
                                         4.0, kTileSlowMaxMs);
    if (ms > slow) n = std::max(kTileMin, (t * 3 / 4) & ~1);
    else if (ms < 0.4 * slow) n = std::min(kTile, t + 8);
    if (n != t) g_tile.store(n, std::memory_order_relaxed);
}
#endif
static int tileNow() {
#if defined(UARO_UPSCALE_DML)
    if (g_dml) return g_tile.load(std::memory_order_relaxed) >= kDmlTiles[0] ? kDmlTiles[0] : kDmlTiles[1];
#endif
#if defined(CLIENT_WITH_UPSCALE)
    return g_tile.load(std::memory_order_relaxed);
#else
    return 0;
#endif
}

bool upscaleNow(const u8* rgba, int w, int h, std::vector<u8>& out, const std::function<bool()>& mayGo, int* rows) {
    const int from = rows ? std::clamp(*rows, 0, std::max(h, 0)) : 0;  // rows done by an earlier run (in `out`)
#if defined(CLIENT_WITH_UPSCALE)
#if defined(UARO_UPSCALE_DML)
    if (g_dml && rgba && w > 0 && h > 0) {
        // DirectML: tiles of the two static shapes (a band takes the size of the moment), the image's edge pixels
        // repeated past it
        const int ow = w * kNet, oh = h * kNet;
        if (from == 0) out.clear();
        out.resize(static_cast<usize>(ow) * oh * 4, 255);
        for (int y0 = from, band = 0; y0 < h; y0 += band) {
            if (rows) *rows = y0;
            Dml::Net& n = g_dml->net[g_tile.load(std::memory_order_relaxed) >= kDmlTiles[0] ? 0 : 1];
            const int side = n.tile + 2 * kPad;
            const usize plane = static_cast<usize>(side) * side;
            const int outW = n.tile * kNet;
            band = n.tile;
            for (int x0 = 0; x0 < w; x0 += n.tile) {
                if (mayGo && !mayGo()) return false;
                const auto t0 = std::chrono::steady_clock::now();
                const int tw = std::min(n.tile, w - x0), th = std::min(n.tile, h - y0);
                for (int c = 0; c < 3; ++c)
                    for (int yy = 0; yy < side; ++yy) {
                        const int sy = std::clamp(y0 - kPad + yy, 0, h - 1);
                        const u8* row = rgba + static_cast<usize>(sy) * w * 4;
                        float* dst = n.in.data() + c * plane + static_cast<usize>(yy) * side;
                        for (int xx = 0; xx < side; ++xx)
                            dst[xx] = row[std::clamp(x0 - kPad + xx, 0, w - 1) * 4 + c] * (1.0f / 255.0f);
                    }
                std::string why;
                if (!runDml(n, &why)) {
                    static std::atomic<int> warned{0};
                    if (warned.fetch_add(1) < 3) log::warn("upscale: DirectML tile failed: {}", why);
                    return false;
                }
                for (int c = 0; c < 3; ++c) {
                    const float* src0 = n.out.data() + static_cast<usize>(c) * outW * outW;
                    for (int yy = 0; yy < th * kNet; ++yy) {
                        const float* src = src0 + static_cast<usize>(yy) * outW;
                        u8* dst = out.data() + (static_cast<usize>(y0 * kNet + yy) * ow + x0 * kNet) * 4 + c;
                        for (int xx = 0; xx < tw * kNet; ++xx)
                            dst[xx * 4] = static_cast<u8>(std::clamp(src[xx] * 255.0f + 0.5f, 0.0f, 255.0f));
                    }
                }
                adaptTile(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
            }
        }
        bool opaque = true;
        for (usize i = 3; i < static_cast<usize>(w) * h * 4 && opaque; i += 4) opaque = rgba[i] == 255;
        if (!opaque) alphaX2(rgba, w, h, out);
        return true;
    }
#endif
#if !defined(UARO_UPSCALE_NCNN)
    (void)mayGo, (void)from;
    return false;
#else
    if (!g_engine || !g_engine->ok || !rgba || w <= 0 || h <= 0) return false;
    const int ow = w * kNet, oh = h * kNet;
    if (from == 0) out.clear();
    out.resize(static_cast<usize>(ow) * oh * 4, 255);
    // Bands of the current tile size; each tile in a band takes the size of the moment as its width (S.'s 0.0.729 log:
    // a 96 tile took up to 82 ms next to the game's frame, so the size follows the time a tile takes).
    for (int y0 = from, band = 0; y0 < h; y0 += band) {
        if (rows) *rows = y0;
        band = std::min(g_tile.load(std::memory_order_relaxed), h - y0);
        for (int x0 = 0, step = 0; x0 < w; x0 += step) {
            if (mayGo && !mayGo()) return false;
            step = std::min(g_tile.load(std::memory_order_relaxed), w - x0);
            const int tw = step, th = band;
            const auto t0 = std::chrono::steady_clock::now();
            // as waifu2x-ncnn-vulkan: edge pixels repeat into the padding, and the tile is made even for the x2
            const int pw = tw + 2 * kPad + (tw & 1), ph = th + 2 * kPad + (th & 1);
            ncnn::Mat in(pw, ph, 3);
            for (int c = 0; c < 3; ++c) {
                float* plane = in.channel(c);
                for (int yy = 0; yy < ph; ++yy) {
                    const int sy = std::clamp(y0 - kPad + yy, 0, h - 1);
                    const u8* row = rgba + static_cast<usize>(sy) * w * 4;
                    float* dst = plane + static_cast<usize>(yy) * pw;
                    for (int xx = 0; xx < pw; ++xx)
                        dst[xx] = row[std::clamp(x0 - kPad + xx, 0, w - 1) * 4 + c] * (1.0f / 255.0f);
                }
            }
            ncnn::Extractor ex = g_engine->net.create_extractor();
            ex.input("Input1", in);
            ncnn::Mat o;
            // the net crops the padding itself: its output starts at the tile's corner, (pw - 2*kPad) * 2 wide
            if (ex.extract("Eltwise4", o) != 0 || o.w < tw * kNet || o.h < th * kNet || o.c != 3) return false;
            adaptTile(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
            for (int c = 0; c < 3; ++c) {
                const float* plane = o.channel(c);
                for (int yy = 0; yy < th * kNet; ++yy) {
                    const float* src = plane + static_cast<usize>(yy) * o.w;
                    u8* dst = out.data() + (static_cast<usize>(y0 * kNet + yy) * ow + x0 * kNet) * 4 + c;
                    for (int xx = 0; xx < tw * kNet; ++xx)
                        dst[xx * 4] = static_cast<u8>(std::clamp(src[xx] * 255.0f + 0.5f, 0.0f, 255.0f));
                }
            }
        }
    }
    bool opaque = true;
    for (usize i = 3; i < static_cast<usize>(w) * h * 4 && opaque; i += 4) opaque = rgba[i] == 255;
    if (!opaque) alphaX2(rgba, w, h, out);
    return true;
#endif  // UARO_UPSCALE_NCNN
#else
    (void)rgba, (void)w, (void)h, (void)out, (void)mayGo, (void)from;
    return false;
#endif
}

// ---- the service ---------------------------------------------------------------------------------------------------

// The queue's lock. A Background thread holds it at normal priority (NormalPriorityScope); a wait of any other thread is
// counted for the hitch line ("x2lock").
struct Locked {
    NormalPriorityScope prio;  // before lk: lowered again only after the unlock
    std::unique_lock<std::mutex> lk;
    explicit Locked(std::mutex& m) : lk(m, std::try_to_lock) {
        if (lk.owns_lock()) return;
        const prof::Scope wait(isBackgroundThread() ? prof::kCount : prof::Lock);
        lk.lock();
    }
};

struct Service::Impl {
    mutable std::mutex mu;
    std::condition_variable cv;
    std::thread thread;
    // New jobs go here first: a thread of its own answers the ones kept from an earlier run at once, while the upscale
    // thread is busy with a big one (S. 20.12: «эмблемы не подтянулись с ленивого кеша, а пересчитались» -- a kept
    // emblem waited behind a sheet going at one tile in 17 frames); the rest move on to `jobs`
    std::deque<std::pair<u32, Job>> probe;
    std::condition_variable probeCv;
    std::thread probeThread;
    // Upscaled results go here: a third thread compresses them (BC7 / BC3) and writes them to disk, so the upscale
    // thread goes on to its next image at once (S. 20.12: «обработки кешей должны быть в раздельных потоках»)
    struct Keep {
        Done d;
        u64 key = 0;
        std::function<void(texcache::Entry&)> finish;
        std::function<texcache::Entry(const texcache::Entry&)> relief;
        bool reliefOnly = false;  // the picture is on disk (key), read back for its relief
        bool part = false;        // was taken up from a kept part: that one goes
        int scale = 0;
    };
    std::deque<Keep> keep;
    std::condition_variable keepCv;
    // The same picture asked again while it is being made (another map's job, the session history's) is read, not made
    // twice: `made` = kept since the start, `keeping` = in keepRun's hands, `after` = the jobs waiting for those
    std::unordered_set<u64> made, keeping;
    std::vector<std::pair<u32, Job>> after;
    void kept(u64 key, bool onDisk) {  // under mu
        keeping.erase(key);
        if (onDisk) made.insert(key);
        for (auto it = after.begin(); it != after.end();) {
            if (it->second.key != key) {
                ++it;
                continue;
            }
            probe.push_back(std::move(*it));
            it = after.erase(it);
        }
        probeCv.notify_one();
    }
    std::thread keepThread;
    bool stop = false;
    SourceIndex index;    // asset -> its result: the expiry (probe thread; main thread only before / after it)
    std::string indexPath;
    Clock::time_point indexSaved = Clock::now();
    int skip = 0;         // frames to leave alone after each tile while the game misses its fps (thread only)
    int perFrame = 1;     // tiles the last frame took (thread only; the log line)
    double tileEstMs = 8.0;  // a tile's time, averaged (thread only)
    bool atExit = false;  // stopped by the static destructor: ncnn's own statics may be gone, leave the engine
    bool started = false;
    // queue by priority, per group: one job per tag
    std::map<int, std::deque<std::pair<u32, Job>>> jobs;  // prio -> (epoch, job)
    std::set<std::string> tags[kGroups];
    std::vector<Done> done[kGroups];
    std::unordered_map<std::string, usize> held;  // a map ("name#") -> bytes of its results in done[kMap]
    static std::string ownerOf(const std::string& tag) { return tag.substr(0, tag.find('#') + 1); }
    static usize sizeOf(const Done& d) {
        return d.e.chain.size() + d.e.rgba.size() + d.relief.chain.size() + d.relief.rgba.size();
    }
    void addDone(Done&& d) {
        if (d.group == kMap) held[ownerOf(d.tag)] += sizeOf(d);
        done[d.group].push_back(std::move(d));
    }
    void goneDone(const Done& d) {  // before it is moved out
        if (d.group != kMap) return;
        const auto it = held.find(ownerOf(d.tag));
        if (it == held.end()) return;
        it->second -= std::min(it->second, sizeOf(d));
        if (it->second == 0) held.erase(it);
    }
    // the first job to look up whose map takes results (probe.size() = none)
    usize nextProbe() const {
        const bool anyFull = std::any_of(held.begin(), held.end(), [](const auto& h) { return h.second >= kOwnerHold; });
        if (!anyFull) return 0;
        for (usize i = 0; i < probe.size(); ++i) {
            const Job& j = probe[i].second;
            if (j.group != kMap) return i;
            const auto it = held.find(ownerOf(j.tag));
            if (it == held.end() || it->second < kOwnerHold) return i;
        }
        return probe.size();
    }
    u32 epochs[kGroups] = {1, 1, 1, 1};
    // the session history (kHistory): its jobs' keys (an owner asking for one again takes it back) and source bytes
    std::unordered_map<u64, int> historyKeys;
    usize historyBytes = 0;
    usize historyJobs = 0;
    bool historyFullLogged = false;
    // sources kept in RAM for it: a 16th of the machine's memory, 512 MB to 4 GB (S. 21.12 log: 768 MB ran full on a
    // 32 GB PC)
    static usize historyMaxBytes() {
        static const usize v = [] {
            const i64 kb = readMemInfo().totalKb;
            const u64 b = kb > 0 ? static_cast<u64>(kb) * 1024 / 16 : 768ull << 20;
            return static_cast<usize>(std::clamp<u64>(b, 512ull << 20, 4ull << 30));
        }();
        return v;
    }
    // a dropped job -> the history (under mu); false: not kept (full, unnamed, the x2 off)
    bool toHistory(Job& j) {
        if (j.key == 0 || j.group == kHistory || j.group == kUi) return false;
        if (historyBytes + j.rgba.size() > historyMaxBytes()) {
            if (!historyFullLogged) log::info("upscale: session history full ({} MB of sources): the rest dropped",
                                              historyBytes >> 20);
            historyFullLogged = true;
            return false;
        }
        if (!tags[kHistory].insert(j.tag).second) return false;
        historyBytes += j.rgba.size();
        ++historyJobs;
        ++historyKeys[j.key];
        j.group = kHistory;
        j.prio = kPrioHistory;
        probe.emplace_back(epochs[kHistory], std::move(j));
        return true;
    }
    // a history job left the queue (run, from the cache, or taken back)
    void historyGone(const Job& j) {
        historyBytes -= std::min(historyBytes, j.rgba.size());
        if (historyJobs) --historyJobs;
        if (auto it = historyKeys.find(j.key); it != historyKeys.end() && --it->second <= 0) historyKeys.erase(it);
    }
    Stats st;
    std::string device;
    std::string why;
    CpuMeter cpu;
};

Service& Service::get() {
    static Service s;
    return s;
}

Service::Impl* Service::impl() {
    if (!impl_) impl_ = new Impl;
    return impl_;
}

void Service::shutdown() {
    if (!impl_) return;
    {
        Locked lk(impl_->mu);
        impl_->stop = true;
    }
    impl_->cv.notify_all();
    impl_->probeCv.notify_all();
    impl_->keepCv.notify_all();
    if (impl_->probeThread.joinable()) impl_->probeThread.join();
    if (impl_->keepThread.joinable()) impl_->keepThread.join();
    if (impl_->thread.joinable()) impl_->thread.join();  // it frees the engine on its way out
    if (impl_->index.dirty() && !impl_->indexPath.empty()) impl_->index.save(impl_->indexPath);
    enabled_ = false;
    ready_ = false;
}

Service::~Service() {
    if (!impl_) return;
    // Not shut down before exit (Application does): ncnn's Vulkan instance -- a static of its own, made after this
    // one -- is already destroyed here, and freeing the net then crashed (found 20.12). Stop without freeing.
    {
        Locked lk(impl_->mu);
        impl_->stop = true;
        impl_->atExit = true;
    }
    impl_->cv.notify_all();
    impl_->probeCv.notify_all();
    impl_->keepCv.notify_all();
    if (impl_->probeThread.joinable()) impl_->probeThread.join();
    if (impl_->keepThread.joinable()) impl_->keepThread.join();
    if (impl_->thread.joinable()) impl_->thread.join();
    if (impl_->index.dirty() && !impl_->indexPath.empty()) impl_->index.save(impl_->indexPath);
    delete impl_;
    impl_ = nullptr;
}

void Service::open(const std::string& cacheDir, u64 limitBytes) {
    impl();
    store_.setKeepAll(true);  // S. 20.12: never ages out -- at the cap new results are just not kept
    store_.open(cacheDir, limitBytes);
    impl_->indexPath = cacheDir + "/index.bin";
    impl_->index.load(impl_->indexPath);
}

void Service::setLimit(u64 limitBytes) { store_.setLimit(limitBytes); }

void Service::setEnabled(bool on) {
    Impl* m = impl();
    if (!available()) on = false;
    {
        Locked lk(m->mu);
        enabled_ = on && !broken_;
        if (!enabled_) {
            for (auto& [p, q] : m->jobs) m->st.dropped += q.size();
            m->jobs.clear();
            m->st.dropped += m->probe.size();
            m->probe.clear();
            for (auto& t : m->tags) t.clear();
        }
        if (enabled_ && !m->started) {
            m->started = true;
            m->thread = std::thread([this] { run(); });
            m->probeThread = std::thread([this] { probeRun(); });
            m->keepThread = std::thread([this] { keepRun(); });
        }
    }
    m->cv.notify_all();
    m->probeCv.notify_all();
}

std::string Service::device() const {
    if (!impl_) return {};
    Locked lk(impl_->mu);
    return impl_->device;
}

void Service::push(Job j) {
    if (!enabled_ || broken_ || j.w <= 0 || j.h <= 0 || j.rgba.size() != static_cast<usize>(j.w) * j.h * 4 ||
        j.group >= kGroups)
        return;
    Impl* m = impl();
    {
        j.scale = j.scale == 4 ? 4 : scale();
        // past the GPU's texture size (16384 on the PCs here) a factor step less: an x8 of a 2048+ image
        while (j.scale > 2 && std::max(j.w, j.h) * j.scale > 16384) j.scale /= 2;
        Locked lk(m->mu);
        if (!m->tags[j.group].insert(j.tag).second) return;
        if (m->historyKeys.count(j.key)) {  // in the session history: the owner's job replaces it
            auto same = [&](const std::pair<u32, Job>& pj) {
                if (pj.second.group != kHistory || pj.second.key != j.key) return false;
                m->tags[kHistory].erase(pj.second.tag);
                m->historyGone(pj.second);
                return true;
            };
            std::erase_if(m->probe, same);
            if (auto it = m->jobs.find(kPrioHistory); it != m->jobs.end()) {
                std::erase_if(it->second, same);
                if (it->second.empty()) m->jobs.erase(it);
            }
        }
        const u32 ep = m->epochs[j.group];
        m->probe.emplace_back(ep, std::move(j));
        ++m->st.queued;
    }
    m->probeCv.notify_one();
}

// An upscaled result: compressed (Job::finish), written to disk, then handed to the game.
void Service::keepRun() {
    Impl* m = impl_;
    configureCurrentThread(ThreadRole::Background, "upscale keep");  // lowest priority: the game keeps the cores
    for (;;) {
        Impl::Keep k;
        bool closing = false;
        {
            Locked lk(m->mu);
            m->keepCv.wait(lk.lk, [&] { return m->stop || !m->keep.empty(); });
            if (m->keep.empty() || (m->stop && m->atExit)) break;
            closing = m->stop;
            k = std::move(m->keep.front());
            m->keep.pop_front();
        }
        if (closing) {  // the game closes: kept as it is, finished the next time (compressing takes seconds)
            if (k.reliefOnly || k.key == 0 || k.scale == 0) continue;
            const int w = k.d.e.w / k.scale, h = k.d.e.h / k.scale;
            Part p;
            p.whole = true;
            p.factor = k.scale;
            p.src = std::move(k.d.e.rgba);
            if (static_cast<usize>(w) * h >= 256u * 256u) store_.put(partKey(k.key), packPart(std::move(p), w, h));
            continue;
        }
        if (k.reliefOnly) {
            {
                Locked lk(m->mu);
                if (m->stop || m->epochs[k.d.group] != k.d.epoch || m->tags[k.d.group].erase(k.d.tag) == 0) continue;
            }
            if (auto e = store_.get(k.key)) k.d.relief = k.relief(*e);
            if (k.d.relief.w == 0) continue;
            store_.put(reliefKey(k.key), k.d.relief);
            Locked lk(m->mu);
            if (!m->stop && m->epochs[k.d.group] == k.d.epoch) m->addDone(std::move(k.d));
            continue;
        }
        if (k.relief) k.d.relief = k.relief(k.d.e);
        if (k.finish) k.finish(k.d.e);
        if (k.key != 0) {
            const bool kept = store_.put(k.key, k.d.e);
            if (k.d.relief.w > 0) store_.put(reliefKey(k.key), k.d.relief);
            if (k.part) store_.remove(partKey(k.key));
            Locked lk(m->mu);
            m->kept(k.key, kept);
        }
        Locked lk(m->mu);
        m->tags[k.d.group].erase(k.d.tag);
        if (m->stop || m->epochs[k.d.group] != k.d.epoch) continue;
        ++m->st.done;
        if (k.d.group == kHistory) {  // only kept on disk: nobody takes it
            ++m->st.history;
            continue;
        }
        m->addDone(std::move(k.d));
    }
}

// Kept from an earlier run: answered here, no room needed; else on to the upscale thread's queue.
void Service::probeRun() {
    Impl* m = impl_;
    configureCurrentThread(ThreadRole::Background, "upscale cache");  // lowest priority: the game keeps the cores
    for (;;) {
        u32 ep = 0;
        Job j;
        {
            Locked lk(m->mu);
            usize at = 0;
            m->probeCv.wait(lk.lk, [&] { return m->stop || (at = m->nextProbe()) < m->probe.size(); });
            if (m->stop) break;
            ep = m->probe[at].first;
            j = std::move(m->probe[at].second);
            m->probe.erase(m->probe.begin() + static_cast<std::ptrdiff_t>(at));
        }
        if (j.key == 0 && j.keyKind) j.key = texcache::keyOf(j.keyKind, j.rgba.data(), j.rgba.size(), j.keyVariant);
        // the asset changed: its older result goes (S. 20.12). Each factor's results are kept apart: Upscale Size
        // switched to x2 and back made everything anew (S. 26.12 log: 85 deleted within a minute)
        if (j.src && j.key)
            if (const u64 old = m->index.replace(j.src ^ (static_cast<u64>(j.scale) * 0x9E3779B97F4A7C15ull), j.key)) {
                store_.remove(old);
                store_.remove(reliefKey(old));
                store_.remove(partKey(old));
                Locked lk(m->mu);
                m->made.erase(old);
                if (++m->st.expired <= 40)  // a picture that keeps coming with other pixels is made anew each time
                    log::info("upscale: the kept result of '{}' ({}x{}, group {}) is of older pixels: deleted",
                              j.tag, j.w, j.h, j.group);
            }
        if (m->index.dirty() && !m->indexPath.empty() && msSince(m->indexSaved) > 30000.0) {
            m->index.save(m->indexPath);
            m->indexSaved = Clock::now();
        }
        if (j.key != 0)
            if (auto e = store_.get(j.key); e && e->w > 0 && e->h > 0 && (!e->rgba.empty() || !e->chain.empty())) {
                std::optional<texcache::Entry> relief;
                if (j.relief && j.group != kHistory) relief = store_.get(reliefKey(j.key));
                Locked lk(m->mu);
                ++m->st.cached;
                m->tags[j.group].erase(j.tag);
                if (j.group == kHistory) {
                    m->historyGone(j);
                    continue;
                }
                if (m->stop || m->epochs[j.group] != ep) continue;
                ++m->st.done;
                Done d{j.group, ep, j.tag, {}, true, {}};
                if (relief) d.relief = std::move(*relief);
                const bool make = j.relief && d.relief.w == 0;
                if (!j.reliefOnly) d.e = std::move(*e);
                if (d.e.w > 0 || d.relief.w > 0) m->addDone(std::move(d));
                if (make) {
                    m->tags[j.group].insert(j.tag);  // dropped with its map / group until it is made
                    // kept before the reliefs were: made now, on the writer's thread
                    m->keep.push_back(Impl::Keep{Done{j.group, ep, j.tag, {}, true, {}}, j.key, {}, std::move(j.relief), true});
                    m->keepCv.notify_one();
                }
                continue;
            }
        if (j.reliefOnly) {  // its picture is not kept: nothing to make a relief of
            Locked lk(m->mu);
            m->tags[j.group].erase(j.tag);
            if (j.group == kHistory) m->historyGone(j);
            continue;
        }
        {
            Locked lk(m->mu);
            if (m->stop) break;
            if (broken_ || !enabled_ || m->epochs[j.group] != ep) {  // dropped meanwhile (its tag went too)
                if (j.group == kHistory) m->historyGone(j);
                continue;
            }
            const int prio = j.prio;
            m->jobs[prio].emplace_back(ep, std::move(j));
        }
        m->cv.notify_one();
    }
}

bool Service::queued(u32 group, const std::string& tag) const {
    if (!impl_ || group >= kGroups) return false;
    Locked lk(impl_->mu);
    return impl_->tags[group].count(tag) != 0;
}

void Service::takeDone(u32 group, std::vector<Done>& out, usize max, const std::string& prefix,
                       usize maxBytes) {
    if (!impl_ || group >= kGroups) return;
    Locked lk(impl_->mu);
    auto& d = impl_->done[group];
    usize taken = 0, bytes = 0;
    for (auto it = d.begin(); it != d.end() && taken < max && bytes < maxBytes;) {
        if (!prefix.empty() && it->tag.compare(0, prefix.size(), prefix) != 0) {
            ++it;
            continue;
        }
        bytes += Impl::sizeOf(*it);
        impl_->goneDone(*it);
        out.push_back(std::move(*it));
        it = d.erase(it);
        ++taken;
    }
    if (taken > 0 && group == kMap) impl_->probeCv.notify_one();  // room for its next ones
}

bool Service::feedOn(const std::string& prefix) const {
    if (!impl_) return true;
    Locked lk(impl_->mu);
    usize bytes = 0;
    for (const auto& [ep, j] : impl_->probe)
        if (j.group == kMap && j.tag.compare(0, prefix.size(), prefix) == 0) bytes += j.rgba.size();
    return bytes < kOwnerHold / 2;
}

usize Service::heldBytes() const {
    if (!impl_) return 0;
    Locked lk(impl_->mu);
    usize n = 0;
    for (const auto& [o, b] : impl_->held) n += b;
    return n;
}

void Service::dropTags(u32 group, const std::string& prefix) {
    if (!impl_ || group >= kGroups || prefix.empty()) return;
    Impl* m = impl_;
    std::vector<Done> gone;   // freed after the lock, on another thread
    std::vector<Job> moved;  // to the session history
    Locked lk(m->mu);
    auto mine = [&](const std::string& tag) { return tag.compare(0, prefix.size(), prefix) == 0; };
    {
        const usize before = m->probe.size();
        std::erase_if(m->probe, [&](auto& pj) {
            if (pj.second.group != group || !mine(pj.second.tag)) return false;
            moved.push_back(std::move(pj.second));
            return true;
        });
        m->st.dropped += before - m->probe.size();
    }
    for (auto it = m->jobs.begin(); it != m->jobs.end();) {
        auto& q = it->second;
        const usize before = q.size();
        q.erase(std::remove_if(q.begin(), q.end(),
                               [&](auto& pj) {
                                   if (pj.second.group != group || !mine(pj.second.tag)) return false;
                                   moved.push_back(std::move(pj.second));
                                   return true;
                               }),
                q.end());
        m->st.dropped += before - q.size();
        it = q.empty() ? m->jobs.erase(it) : std::next(it);
    }
    std::erase_if(m->tags[group], mine);
    if (enabled_ && !broken_)
        for (Job& j : moved) m->toHistory(j);
    m->probeCv.notify_one();
    auto& d = m->done[group];
    for (Done& x : d)
        if (mine(x.tag)) m->goneDone(x), gone.push_back(std::move(x)), x.tag = prefix;  // (its tag moved with it)
    d.erase(std::remove_if(d.begin(), d.end(), [&](const Done& x) { return mine(x.tag); }), d.end());
    lk.lk.unlock();
    freeLater(std::move(gone));
    freeLater(std::move(moved));  // what the history did not take
}

u32 Service::dropGroup(u32 group) {
    if (group >= kGroups) return 0;
    Impl* m = impl();
    std::vector<Done> gone;
    std::vector<Job> moved;  // to the session history
    Locked lk(m->mu);
    const u32 ep = ++m->epochs[group];
    {
        const usize before = m->probe.size();
        std::erase_if(m->probe, [&](auto& pj) {
            if (pj.second.group != group) return false;
            moved.push_back(std::move(pj.second));
            return true;
        });
        m->st.dropped += before - m->probe.size();
    }
    for (auto it = m->jobs.begin(); it != m->jobs.end();) {
        auto& q = it->second;
        const usize before = q.size();
        q.erase(std::remove_if(q.begin(), q.end(),
                               [&](auto& pj) {
                                   if (pj.second.group != group) return false;
                                   moved.push_back(std::move(pj.second));
                                   return true;
                               }),
                q.end());
        m->st.dropped += before - q.size();
        it = q.empty() ? m->jobs.erase(it) : std::next(it);
    }
    m->tags[group].clear();
    gone.swap(m->done[group]);
    if (group == kMap) m->held.clear();
    if (enabled_ && !broken_)
        for (Job& j : moved) m->toHistory(j);
    m->probeCv.notify_one();
    lk.lk.unlock();
    freeLater(std::move(gone));
    freeLater(std::move(moved));
    return ep;
}

u32 Service::epoch(u32 group) const {
    if (!impl_ || group >= kGroups) return 0;
    Locked lk(impl_->mu);
    return impl_->epochs[group];
}

usize Service::pending() const {
    if (!impl_) return 0;
    Locked lk(impl_->mu);
    usize n = 0;
    for (const auto& [p, q] : impl_->jobs) n += q.size();
    return n + impl_->probe.size() - std::min(n + impl_->probe.size(), impl_->historyJobs);  // the history apart
}

usize Service::historyPending() const {
    if (!impl_) return 0;
    Locked lk(impl_->mu);
    return impl_->historyJobs;
}

Stats Service::stats() const {
    if (!impl_) return {};
    Locked lk(impl_->mu);
    return impl_->st;
}

std::string Service::statusLine() const {
    const Stats s = stats();
    std::string state = !available() ? "not in this build" : broken_ ? "off (" + (impl_ ? impl_->why : "") + ")"
                         : !enabled_ ? "off" : ready_ ? "on x" + std::to_string(scale()) : "starting";
    std::string hist;  // the session history (S. 21.12)
    {
        const usize hq = historyPending();
        if (hq || s.history)
            hist = "session history " + std::to_string(hq) + " queued / " + std::to_string(s.history) + " done, ";
    }
    char buf[520];
    std::snprintf(buf, sizeof buf,
                  "upscale: %s, %zu queued, %llu done (%llu from cache, %llu failed, %llu expired), %.1f Mpx, work %.1f s, "
                  "%s"
                  "waited %.1f s for room, %llu tiles (longest %llu ms, side now %d, frames skipped now %d, tiles a frame %d, gpu free %.1f ms a frame, tile ~%.0f ms), %.0f MB waiting in RAM, %.2f GB kept of %.0f GB",
                  state.c_str(), pending(), static_cast<unsigned long long>(s.done), static_cast<unsigned long long>(s.cached),
                  static_cast<unsigned long long>(s.failed), static_cast<unsigned long long>(s.expired), s.pixels / 1e6, s.workMs / 1000.0, hist.c_str(), s.waitMs / 1000.0,
                  static_cast<unsigned long long>(s.tiles), static_cast<unsigned long long>(s.maxTileMs), tileNow(), impl_ ? impl_->skip : 0, impl_ ? impl_->perFrame : 1,
                  static_cast<double>(load().gpuFreeMs.load()), impl_ ? impl_->tileEstMs : 0.0, static_cast<double>(heldBytes()) / 1048576.0,
                  store_.bytes() / 1073741824.0, store_.limit() / 1073741824.0);
    return buf;
}

void Service::run() {
    Impl* m = impl_;
    {
        std::string why, dev;
        const bool ok = initEngine(why, dev);
        Locked lk(m->mu);
        m->device = dev;
        if (!ok) {
            m->why = why;
            broken_ = true;
            enabled_ = false;
            for (auto& [p, q] : m->jobs) m->st.dropped += q.size();
            m->jobs.clear();
            m->st.dropped += m->probe.size();
            m->probe.clear();
            for (auto& t : m->tags) t.clear();
            log::warn("upscale: lazy upscale is off for this run -- {}", why);
        }
        if (!ok) {
            shutdownEngine();
            return;
        }
        ready_ = true;
        log::info("upscale: waifu2x cunet x2 (denoise 3) ready on '{}' ({}), cache {} ({:.1f} GB of {:.0f} GB)",
                  dev, engineName(), store_.dir(), store_.bytes() / 1073741824.0, store_.limit() / 1073741824.0);
    }
    for (;;) {
        u32 ep = 0;
        Job j;
        {
            Locked lk(m->mu);
            m->cv.wait(lk.lk, [&] { return m->stop || (enabled_ && !m->jobs.empty()); });
            if (m->stop) break;
            auto it = m->jobs.begin();
            ep = it->second.front().first;
            j = std::move(it->second.front().second);
            it->second.pop_front();
            if (it->second.empty()) m->jobs.erase(it);
            if (j.group == kHistory) m->historyGone(j);
            const bool keeping = m->keeping.count(j.key) != 0;
            if (keeping || m->made.erase(j.key)) {  // made since it was looked up
                if (j.group == kHistory) {
                    m->tags[kHistory].erase(j.tag);
                } else if (m->epochs[j.group] == ep) {
                    if (keeping) m->after.emplace_back(ep, std::move(j));
                    else m->probe.emplace_back(ep, std::move(j));
                    m->probeCv.notify_one();
                }
                continue;
            }
        }
        auto stale = [&] {
            Locked lk(m->mu);
            return m->stop || !enabled_ || m->epochs[j.group] != ep;
        };
        // (kept results and the expiry: probeRun, before a job gets here; compress + write: keepRun, after)
        // wait for room before every tile
        u64 lastFrame = load().frames.load();
        int tilesThisFrame = 0;
        double spentMs = 0.0;  // this frame's tiles so far
        auto lastTile = Clock::now();
        bool first = true;
        auto mayGo = [&]() {
            double tileMs = 0.0;
            if (!first) {  // the tile just run: counted
                tileMs = msSince(lastTile);
                m->tileEstMs = m->tileEstMs * 0.8 + tileMs * 0.2;
                load().tileFrame.store(load().frames.load());
                load().lastTileMs.store(static_cast<float>(tileMs));
                Locked lk(m->mu);
                ++m->st.tiles;
                m->st.maxTileMs = std::max(m->st.maxTileMs, static_cast<u64>(tileMs));
            }
            const auto t0 = Clock::now();
            // Tiles go into the GPU time the game's frame leaves free (Load::gpuFreeMs, S. 20.12 «апскейл в окне считает
            // запас по видеокарте, а не по FPS»): the next one in this frame while it fits in 80 % of that, else after
            // the next frame. Frames over 10 % late: one every 2, 4 .. 16 frames, halved again once there is room; a
            // tile longer than a frame's room: one every as many frames as it needs of that room.
            if (load().minimized.load()) {
                m->skip = 0;
            } else {
                spentMs += tileMs;
                const float freeMs = load().gpuFreeMs.load();
                const bool late = load().late.load();
                const bool fits = !late && freeMs >= 0.0f && spentMs + m->tileEstMs <= 0.8 * freeMs;
                if (!fits) {
                    // late frames / no figure: back off 2, 4 .. 16 frames. A tile just longer than a frame's free time
                    // (the frames on time): as many frames as its time takes of that, not the 16 -- S. 22.12 log: a
                    // 14 ms tile against 13.9 ms free ran one tile every 17 frames for minutes (2-3 tiles a second)
                    if (late || freeMs < 0.0f)
                        m->skip = std::min(16, std::max(1, m->skip * 2));
                    else if (m->tileEstMs > 0.8 * freeMs)
                        m->skip = std::clamp(static_cast<int>(std::ceil(m->tileEstMs / std::max(0.8 * freeMs, 1.0))), 1, 16);
                    else
                        m->skip /= 2;
                    const u64 until = lastFrame + 1 + static_cast<u64>(m->skip);
                    for (int i = 0; i < 100 * (1 + m->skip) && !load().minimized.load() && load().frames.load() < until;
                         ++i) {
                        if (stale()) return false;
                        std::this_thread::sleep_for(std::chrono::milliseconds(1));
                    }
                    if (!first) m->perFrame = std::max(1, tilesThisFrame);
                    tilesThisFrame = 0;
                    spentMs = 0.0;
                }
                ++tilesThisFrame;
            }
            first = false;
            lastFrame = load().frames.load();
            for (;;) {
                if (stale()) return false;
                const Load& l = load();
                const bool room = !l.paused.load() && !l.originals.load() && l.gpuBusy.load() < kGpuMax &&
                                  (l.vramShare.load() <= 0.0f || l.vramShare.load() < kVramMax) && m->cpu.busy() < kCpuMax;
                if (room) break;
                Locked lk(m->mu);
                m->cv.wait_for(lk.lk, std::chrono::milliseconds(250), [&] { return m->stop; });
            }
            const double waited = msSince(t0);
            if (waited > 1.0) {
                Locked lk(m->mu);
                m->st.waitMs += static_cast<u64>(waited);
            }
            lastTile = Clock::now();
            return true;
        };
        const auto t0 = Clock::now();
        // stopped halfway once: on from there (S. 26.12)
        Part part;
        bool resumed = false;
        if (auto kept = store_.get(partKey(j.key)))
            if (auto p = unpackPart(std::move(*kept), j.w, j.h, j.scale)) part = std::move(*p), resumed = true;
        const int factor0 = part.factor, rows0 = part.rows;
        bool ok = true;
        // x4 (S. 20.12): the x2 of the x2; x8 (S. 22.12): once more
        while (ok && !part.whole && part.factor < j.scale) {
            const u8* from = part.factor == 1 ? j.rgba.data() : part.src.data();
            ok = upscaleNow(from, j.w * part.factor, j.h * part.factor, part.out, mayGo, &part.rows);
            if (!ok) break;
            part.src = std::move(part.out);
            part.out.clear();
            part.factor *= kNet;
            part.rows = 0;
        }
        if (!ok) {
            // a small one is quicker made again than kept
            if ((part.factor != factor0 || part.rows != rows0) && static_cast<usize>(j.w) * j.h >= 256u * 256u)
                store_.put(partKey(j.key), packPart(std::move(part), j.w, j.h));
            Locked lk(m->mu);
            m->tags[j.group].erase(j.tag);
            if (!m->stop && m->epochs[j.group] == ep && enabled_) ++m->st.failed;
            else {
                ++m->st.dropped;
                // its owner dropped it mid-way (a location left): the session history takes it (S. 21.12)
                if (!m->stop && enabled_ && !broken_ && m->epochs[j.group] != ep && m->toHistory(j)) m->probeCv.notify_one();
            }
            continue;
        }
        Done d;
        d.group = j.group;
        d.epoch = ep;
        d.tag = j.tag;
        d.e.w = static_cast<u16>(std::min(j.w * j.scale, 65535));
        d.e.h = static_cast<u16>(std::min(j.h * j.scale, 65535));
        d.e.rgba = std::move(part.src);
        {
            Locked lk(m->mu);
            m->st.workMs += static_cast<u64>(msSince(t0));
            m->st.pixels += static_cast<u64>(j.w) * j.h;
            if (j.key) m->keeping.insert(j.key);
            m->keep.push_back(Impl::Keep{std::move(d), j.key, std::move(j.finish), std::move(j.relief), false, resumed, j.scale});
        }
        m->keepCv.notify_one();
    }
    bool atExit = false;
    {
        Locked lk(m->mu);
        atExit = m->atExit;
    }
    if (!atExit) shutdownEngine();
}

}  // namespace uaro::upscale
