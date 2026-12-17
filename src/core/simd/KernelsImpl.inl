// The CPU kernels built twice into one exe (S. 17.12: «совместить х64 и авх2 ехе»): KernelsBase.cpp at the baseline
// ISA, KernelsAvx2.cpp with AVX2 (FMA contraction off: the same results bit for bit); Kernels.cpp picks one by cpuid.
// RULE: nothing here may call an inline / template function of a shared header (std::min, std::vector, ...): the
// linker keeps ONE copy of such a function for the whole program, and an AVX2 copy chosen would crash an old CPU.
// Everything is in an anonymous namespace (internal linkage) or the per-ISA KERNEL_NS; C functions (memcpy) only.
#include <string.h>

#include "core/Types.hpp"

namespace uaro::kern::KERNEL_NS {

namespace {

template <class T> inline T kmin(T a, T b) { return b < a ? b : a; }
template <class T> inline T kmax(T a, T b) { return a < b ? b : a; }
template <class T> inline T kclamp(T v, T lo, T hi) { return v < lo ? lo : (hi < v ? hi : v); }
template <class T> inline void kswap(T& a, T& b) { T t = a; a = b; b = t; }
inline float kabsf(float v) { return v < 0.0f ? -v : v; }
inline int kabsi(int v) { return v < 0 ? -v : v; }

// ---- BC1 / BC3 block encoder (was core/BcEncode.cpp) ----

u16 to565(float r, float g, float b) {
    const int ri = kclamp(static_cast<int>(r * 31.0f / 255.0f + 0.5f), 0, 31);
    const int gi = kclamp(static_cast<int>(g * 63.0f / 255.0f + 0.5f), 0, 63);
    const int bi = kclamp(static_cast<int>(b * 31.0f / 255.0f + 0.5f), 0, 31);
    return static_cast<u16>((ri << 11) | (gi << 5) | bi);
}
void from565(u16 c, int out[3]) {
    const int r = (c >> 11) & 31, g = (c >> 5) & 63, b = c & 31;
    out[0] = (r << 3) | (r >> 2);
    out[1] = (g << 2) | (g >> 4);
    out[2] = (b << 3) | (b >> 2);
}

// Endpoints along the block's principal colour axis (power iteration on the covariance), the classic
// range fit; `use` marks the texels that count (the opaque ones of a cut-out block).
void fitEndpoints(const u8 px[64], const bool use[16], float lo[3], float hi[3]) {
    float mean[3] = {0, 0, 0};
    int n = 0;
    for (int i = 0; i < 16; ++i)
        if (use[i]) {
            for (int k = 0; k < 3; ++k) mean[k] += px[i * 4 + k];
            ++n;
        }
    if (n == 0) {
        lo[0] = lo[1] = lo[2] = hi[0] = hi[1] = hi[2] = 0.0f;
        return;
    }
    for (float& m : mean) m /= static_cast<float>(n);
    float cov[6] = {0, 0, 0, 0, 0, 0};  // rr rg rb gg gb bb
    for (int i = 0; i < 16; ++i) {
        if (!use[i]) continue;
        const float r = px[i * 4] - mean[0], g = px[i * 4 + 1] - mean[1], b = px[i * 4 + 2] - mean[2];
        cov[0] += r * r; cov[1] += r * g; cov[2] += r * b;
        cov[3] += g * g; cov[4] += g * b; cov[5] += b * b;
    }
    float axis[3] = {1.0f, 1.0f, 1.0f};
    for (int it = 0; it < 6; ++it) {
        const float x = cov[0] * axis[0] + cov[1] * axis[1] + cov[2] * axis[2];
        const float y = cov[1] * axis[0] + cov[3] * axis[1] + cov[4] * axis[2];
        const float z = cov[2] * axis[0] + cov[4] * axis[1] + cov[5] * axis[2];
        const float m = kmax(kabsf(x), kmax(kabsf(y), kabsf(z)));
        if (m < 1e-6f) break;
        axis[0] = x / m; axis[1] = y / m; axis[2] = z / m;
    }
    const float len2 = axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2];
    float tmin = 1e30f, tmax = -1e30f;
    for (int i = 0; i < 16; ++i) {
        if (!use[i]) continue;
        const float t = ((px[i * 4] - mean[0]) * axis[0] + (px[i * 4 + 1] - mean[1]) * axis[1] +
                         (px[i * 4 + 2] - mean[2]) * axis[2]) / (len2 > 1e-12f ? len2 : 1.0f);
        tmin = kmin(tmin, t);
        tmax = kmax(tmax, t);
    }
    for (int k = 0; k < 3; ++k) {
        lo[k] = kclamp(mean[k] + axis[k] * tmin, 0.0f, 255.0f);
        hi[k] = kclamp(mean[k] + axis[k] * tmax, 0.0f, 255.0f);
    }
}

int dist2(const u8* p, const int c[3]) {
    const int dr = p[0] - c[0], dg = p[1] - c[1], db = p[2] - c[2];
    return dr * dr + dg * dg + db * db;
}

// Indices for c0/c1 in 4-colour (or BC1 3-colour + transparent) mode; returns the summed error.
u32 assign(const u8 px[64], const bool use[16], u16 c0, u16 c1, bool three, u32& idx) {
    int p[4][3];
    from565(c0, p[0]);
    from565(c1, p[1]);
    for (int k = 0; k < 3; ++k) {
        if (three) {
            p[2][k] = (p[0][k] + p[1][k]) / 2;
            p[3][k] = 0;
        } else {
            p[2][k] = (2 * p[0][k] + p[1][k]) / 3;
            p[3][k] = (p[0][k] + 2 * p[1][k]) / 3;
        }
    }
    idx = 0;
    u32 err = 0;
    for (int i = 0; i < 16; ++i) {
        int best = 0, bestD = 1 << 30;
        if (!use[i]) best = 3;  // three-colour mode: index 3 is the transparent texel
        else
            for (int c = 0; c < (three ? 3 : 4); ++c) {
                const int d = dist2(px + i * 4, p[c]);
                if (d < bestD) { bestD = d; best = c; }
            }
        if (use[i]) err += static_cast<u32>(bestD);
        idx |= static_cast<u32>(best) << (2 * i);
    }
    return err;
}

// Least-squares endpoints for fixed indices (one refinement pass after the range fit).
bool refine(const u8 px[64], const bool use[16], u32 idx, bool three, float lo[3], float hi[3]) {
    float a2 = 0, b2 = 0, ab = 0, ax[3] = {0, 0, 0}, bx[3] = {0, 0, 0};
    for (int i = 0; i < 16; ++i) {
        if (!use[i]) continue;
        const int s = (idx >> (2 * i)) & 3;
        float w;  // weight of c0 for this index
        if (three) w = s == 0 ? 1.0f : s == 1 ? 0.0f : 0.5f;
        else w = s == 0 ? 1.0f : s == 1 ? 0.0f : s == 2 ? 2.0f / 3.0f : 1.0f / 3.0f;
        const float v = 1.0f - w;
        a2 += w * w; b2 += v * v; ab += w * v;
        for (int k = 0; k < 3; ++k) {
            ax[k] += w * px[i * 4 + k];
            bx[k] += v * px[i * 4 + k];
        }
    }
    const float det = a2 * b2 - ab * ab;
    if (kabsf(det) < 1e-6f) return false;
    for (int k = 0; k < 3; ++k) {
        hi[k] = kclamp((ax[k] * b2 - bx[k] * ab) / det, 0.0f, 255.0f);  // c0
        lo[k] = kclamp((bx[k] * a2 - ax[k] * ab) / det, 0.0f, 255.0f);  // c1
    }
    return true;
}

// One colour block. bc1: BC1 (cut-out texels -> 3-colour mode); otherwise BC3's colour half (always 4-colour).
void colourBlock(const u8 px[64], bool bc1, u8 out[8]) {
    bool use[16];
    bool anyCut = false;
    for (int i = 0; i < 16; ++i) {
        use[i] = !bc1 || px[i * 4 + 3] >= 128;
        anyCut |= !use[i];
    }
    const bool three = bc1 && anyCut;
    float lo[3], hi[3];
    fitEndpoints(px, use, lo, hi);
    auto encode = [&](const float a[3], const float b[3], u16& c0, u16& c1, u32& idx) {
        c0 = to565(a[0], a[1], a[2]);
        c1 = to565(b[0], b[1], b[2]);
        // 4-colour needs c0 > c1, 3-colour c0 <= c1 (BC1); BC3's colour block reads 4-colour either way
        if (three ? c0 > c1 : c0 < c1) kswap(c0, c1);
        if (!three && c0 == c1) {  // a flat block: every texel is c0
            idx = 0;
            u32 err = 0;
            int p[3];
            from565(c0, p);
            for (int i = 0; i < 16; ++i) err += use[i] ? static_cast<u32>(dist2(px + i * 4, p)) : 0u;
            return err;
        }
        return assign(px, use, c0, c1, three, idx);
    };
    u16 c0, c1;
    u32 idx;
    u32 err = encode(hi, lo, c0, c1, idx);
    if (err > 0) {  // one least-squares pass; kept only when it is better
        float rlo[3], rhi[3];
        int pc0[3], pc1[3];
        from565(c0, pc0);
        from565(c1, pc1);
        if (refine(px, use, idx, three, rlo, rhi)) {
            u16 r0, r1;
            u32 ridx;
            const u32 rerr = encode(rhi, rlo, r0, r1, ridx);
            if (rerr < err) { c0 = r0; c1 = r1; idx = ridx; err = rerr; }
        }
    }
    out[0] = static_cast<u8>(c0 & 255); out[1] = static_cast<u8>(c0 >> 8);
    out[2] = static_cast<u8>(c1 & 255); out[3] = static_cast<u8>(c1 >> 8);
    out[4] = static_cast<u8>(idx & 255); out[5] = static_cast<u8>((idx >> 8) & 255);
    out[6] = static_cast<u8>((idx >> 16) & 255); out[7] = static_cast<u8>(idx >> 24);
}

// BC3 alpha half: 8-value mode between the block's min and max alpha.
void alphaBlock(const u8 px[64], u8 out[8]) {
    int amin = 255, amax = 0;
    for (int i = 0; i < 16; ++i) {
        amin = kmin<int>(amin, px[i * 4 + 3]);
        amax = kmax<int>(amax, px[i * 4 + 3]);
    }
    out[0] = static_cast<u8>(amax);
    out[1] = static_cast<u8>(amin);
    u64 bits = 0;
    if (amax > amin) {
        int pal[8] = {amax, amin};
        for (int i = 2; i < 8; ++i) pal[i] = ((8 - i) * amax + (i - 1) * amin) / 7;
        for (int i = 0; i < 16; ++i) {
            int best = 0, bestD = 1 << 30;
            for (int c = 0; c < 8; ++c) {
                const int d = kabsi(px[i * 4 + 3] - pal[c]);
                if (d < bestD) { bestD = d; best = c; }
            }
            bits |= static_cast<u64>(best) << (3 * i);
        }
    }
    for (int i = 0; i < 6; ++i) out[2 + i] = static_cast<u8>((bits >> (8 * i)) & 255);
}

void encodeLevel(const u8* rgba, u32 w, u32 h, int f, u8* out) {
    const u32 bw = kmax<u32>(1, (w + 3) / 4), bh = kmax<u32>(1, (h + 3) / 4);
    const usize bs = f == 1 ? 8 : 16;
    u8 px[64];
    for (u32 by = 0; by < bh; ++by)
        for (u32 bx = 0; bx < bw; ++bx) {
            for (int i = 0; i < 16; ++i) {  // texels past a small level's edge repeat its last row/column
                const u32 x = kmin(w - 1, bx * 4 + static_cast<u32>(i % 4));
                const u32 y = kmin(h - 1, by * 4 + static_cast<u32>(i / 4));
                memcpy(px + i * 4, rgba + (static_cast<usize>(y) * w + x) * 4, 4);
            }
            u8* blk = out + (static_cast<usize>(by) * bw + bx) * bs;
            if (f == 1) colourBlock(px, true, blk);
            else {
                alphaBlock(px, blk);
                colourBlock(px, false, blk + 8);
            }
        }
}


}  // namespace

// One level of a BC chain: f = 1 BC1, 3 BC3 (bc::Format).
void bcEncodeLevel(const u8* rgba, u32 w, u32 h, int f, u8* out) { encodeLevel(rgba, w, h, f, out); }

// One mip level down, 2x2 box filter (a 1-texel edge repeats): src pw x ph RGBA8 -> dst nw x nh.
void mipDown(const u8* src, u32 pw, u32 ph, u8* dst, u32 nw, u32 nh) {
    for (u32 y = 0; y < nh; ++y) {
        const u32 y0 = kmin(ph - 1, y * 2), y1 = kmin(ph - 1, y * 2 + 1);
        const u8* r0 = src + static_cast<usize>(y0) * pw * 4;
        const u8* r1 = src + static_cast<usize>(y1) * pw * 4;
        u8* d = dst + static_cast<usize>(y) * nw * 4;
        for (u32 x = 0; x < nw; ++x) {
            const u32 x0 = kmin(pw - 1, x * 2) * 4, x1 = kmin(pw - 1, x * 2 + 1) * 4;
            for (int c = 0; c < 4; ++c)
                d[x * 4 + c] = static_cast<u8>((static_cast<u32>(r0[x0 + c]) + r0[x1 + c] + r1[x0 + c] + r1[x1 + c]) / 4);
        }
    }
}

}  // namespace uaro::kern::KERNEL_NS
