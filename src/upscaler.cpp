#include "upscaler.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace gp2 {

namespace {

inline int color_dist(uint32_t a, uint32_t b) {
    if (a == b) return 0;
    const int dr = static_cast<int>((a >> 16) & 0xFF) - static_cast<int>((b >> 16) & 0xFF);
    const int dg = static_cast<int>((a >> 8) & 0xFF) - static_cast<int>((b >> 8) & 0xFF);
    const int db = static_cast<int>(a & 0xFF) - static_cast<int>(b & 0xFF);
    // Weighted perceptual RGB distance (fast integer approximation of YUV)
    return 2 * dr * dr + 4 * dg * dg + db * db;
}

inline uint32_t blend_argb(uint32_t a, uint32_t b, int weight_b_256) {
    const int wa = 256 - weight_b_256;
    const uint32_t rb = (((a & 0x00FF00FFu) * wa + (b & 0x00FF00FFu) * weight_b_256) >> 8) & 0x00FF00FFu;
    const uint32_t g  = (((a & 0x0000FF00u) * wa + (b & 0x0000FF00u) * weight_b_256) >> 8) & 0x0000FF00u;
    return 0xFF000000u | rb | g;
}

inline uint32_t scale_luma(uint32_t c, int mul_256) {
    const int r = std::min(255, (static_cast<int>((c >> 16) & 0xFF) * mul_256) >> 8);
    const int g = std::min(255, (static_cast<int>((c >> 8) & 0xFF) * mul_256) >> 8);
    const int b = std::min(255, (static_cast<int>(c & 0xFF) * mul_256) >> 8);
    return 0xFF000000u | (static_cast<uint32_t>(r) << 16) |
           (static_cast<uint32_t>(g) << 8) | static_cast<uint32_t>(b);
}

// Crisp integer 2x duplication (paired with SDL_ScaleModeLinear for Sharp-Bilinear on Retina)
void upscale_sharp_2x(const uint32_t* src, uint16_t w, uint16_t h, uint32_t* dst) {
    const int dw = w * 2;
    for (int y = 0; y < h; ++y) {
        const uint32_t* srow = src + y * w;
        uint32_t* drow0 = dst + (y * 2) * dw;
        uint32_t* drow1 = drow0 + dw;
        for (int x = 0; x < w; ++x) {
            const uint32_t c = srow[x];
            drow0[x * 2]     = c;
            drow0[x * 2 + 1] = c;
            drow1[x * 2]     = c;
            drow1[x * 2 + 1] = c;
        }
    }
}

// Fast edge-directed 2x anti-aliasing upscaler (xBR/Scale2x hybrid tuned for 3D software polygons)
void upscale_xbrz_2x(const uint32_t* src, uint16_t w, uint16_t h, uint32_t* dst) {
    constexpr int kEqThresh = 2200; // Perceptual similarity threshold for diagonal edge detection
    const int dw = w * 2;

    for (int y = 0; y < h; ++y) {
        const int ym = (y > 0) ? y - 1 : 0;
        const int yp = (y + 1 < h) ? y + 1 : h - 1;
        const uint32_t* r_top = src + ym * w;
        const uint32_t* r_mid = src + y * w;
        const uint32_t* r_bot = src + yp * w;

        uint32_t* d0 = dst + (y * 2) * dw;
        uint32_t* d1 = d0 + dw;

        for (int x = 0; x < w; ++x) {
            const int xm = (x > 0) ? x - 1 : 0;
            const int xp = (x + 1 < w) ? x + 1 : w - 1;

            const uint32_t E = r_mid[x];
            const uint32_t B = r_top[x];
            const uint32_t H = r_bot[x];
            const uint32_t D = r_mid[xm];
            const uint32_t F = r_mid[xp];

            uint32_t e0 = E, e1 = E, e2 = E, e3 = E;

            // Only smooth when orthogonal neighbors differ (preserves flat regions & crisp 1px lines)
            if (color_dist(B, H) > kEqThresh && color_dist(D, F) > kEqThresh) {
                const int dBD = color_dist(B, D);
                const int dBF = color_dist(B, F);
                const int dHD = color_dist(H, D);
                const int dHF = color_dist(H, F);

                if (dBD <= kEqThresh && color_dist(E, B) > kEqThresh) {
                    const uint32_t diag = blend_argb(B, D, 128);
                    e0 = blend_argb(E, diag, 176);
                }
                if (dBF <= kEqThresh && color_dist(E, B) > kEqThresh) {
                    const uint32_t diag = blend_argb(B, F, 128);
                    e1 = blend_argb(E, diag, 176);
                }
                if (dHD <= kEqThresh && color_dist(E, H) > kEqThresh) {
                    const uint32_t diag = blend_argb(H, D, 128);
                    e2 = blend_argb(E, diag, 176);
                }
                if (dHF <= kEqThresh && color_dist(E, H) > kEqThresh) {
                    const uint32_t diag = blend_argb(H, F, 128);
                    e3 = blend_argb(E, diag, 176);
                }
            }

            d0[x * 2]     = e0;
            d0[x * 2 + 1] = e1;
            d1[x * 2]     = e2;
            d1[x * 2 + 1] = e3;
        }
    }
}

// Contrast-Adaptive Sharpening (CAS-inspired) + 2x sharp upscale
void upscale_cas_2x(const uint32_t* src, uint16_t w, uint16_t h, uint32_t* dst) {
    const int dw = w * 2;
    for (int y = 0; y < h; ++y) {
        const int ym = (y > 0) ? y - 1 : 0;
        const int yp = (y + 1 < h) ? y + 1 : h - 1;
        const uint32_t* r_top = src + ym * w;
        const uint32_t* r_mid = src + y * w;
        const uint32_t* r_bot = src + yp * w;

        uint32_t* d0 = dst + (y * 2) * dw;
        uint32_t* d1 = d0 + dw;

        for (int x = 0; x < w; ++x) {
            const int xm = (x > 0) ? x - 1 : 0;
            const int xp = (x + 1 < w) ? x + 1 : w - 1;

            const uint32_t c = r_mid[x];
            const uint32_t n = r_top[x];
            const uint32_t s = r_bot[x];
            const uint32_t l = r_mid[xm];
            const uint32_t r = r_mid[xp];

            auto sharpen_ch = [](int c0, int n0, int s0, int l0, int r0) -> int {
                const int mn = std::min({c0, n0, s0, l0, r0});
                const int mx = std::max({c0, n0, s0, l0, r0});
                const int avg = (n0 + s0 + l0 + r0) >> 2;
                // Gentle adaptive sharpening clamped to local neighborhood to prevent halos
                int v = c0 + ((c0 - avg) * 3) / 8;
                return std::clamp(v, mn, mx);
            };

            const int cr = sharpen_ch((c >> 16) & 0xFF, (n >> 16) & 0xFF, (s >> 16) & 0xFF,
                                      (l >> 16) & 0xFF, (r >> 16) & 0xFF);
            const int cg = sharpen_ch((c >> 8) & 0xFF, (n >> 8) & 0xFF, (s >> 8) & 0xFF,
                                      (l >> 8) & 0xFF, (r >> 8) & 0xFF);
            const int cb = sharpen_ch(c & 0xFF, n & 0xFF, s & 0xFF, l & 0xFF, r & 0xFF);

            const uint32_t out = 0xFF000000u | (static_cast<uint32_t>(cr) << 16) |
                                 (static_cast<uint32_t>(cg) << 8) | static_cast<uint32_t>(cb);

            d0[x * 2]     = out;
            d0[x * 2 + 1] = out;
            d1[x * 2]     = out;
            d1[x * 2 + 1] = out;
        }
    }
}

// Retro 1996 SVGA CRT Monitor look: subtle scanlines + gentle phosphor boost
void upscale_crt_2x(const uint32_t* src, uint16_t w, uint16_t h, uint32_t* dst) {
    const int dw = w * 2;
    for (int y = 0; y < h; ++y) {
        const uint32_t* srow = src + y * w;
        uint32_t* drow0 = dst + (y * 2) * dw;
        uint32_t* drow1 = drow0 + dw;
        for (int x = 0; x < w; ++x) {
            const uint32_t c = srow[x];
            const uint32_t bright = scale_luma(c, 272); // +6% phosphor glow on main line
            const uint32_t scan   = scale_luma(c, 188); // ~73% luma on scanline gap
            drow0[x * 2]     = bright;
            drow0[x * 2 + 1] = bright;
            drow1[x * 2]     = scan;
            drow1[x * 2 + 1] = scan;
        }
    }
}

} // namespace

const char* FrameUpscaler::mode_name(UpscalerMode mode) {
    switch (mode) {
        case UpscalerMode::Sharp:   return "Sharp 2x";
        case UpscalerMode::Xbrz2x:  return "xBRZ 2x";
        case UpscalerMode::Cas2x:   return "CAS 2x";
        case UpscalerMode::Crt:     return "CRT";
        case UpscalerMode::Linear:  return "Linear";
        case UpscalerMode::Nearest: return "Nearest";
    }
    return "Sharp 2x";
}

bool FrameUpscaler::uses_2x_buffer(UpscalerMode mode) {
    return mode == UpscalerMode::Sharp || mode == UpscalerMode::Xbrz2x ||
           mode == UpscalerMode::Cas2x || mode == UpscalerMode::Crt;
}

void FrameUpscaler::upscale_2x(UpscalerMode mode,
                               const uint32_t* src, uint16_t w, uint16_t h,
                               std::vector<uint32_t>& dst,
                               uint16_t& out_w, uint16_t& out_h) {
    out_w = static_cast<uint16_t>(w * 2);
    out_h = static_cast<uint16_t>(h * 2);
    dst.resize(static_cast<size_t>(out_w) * out_h);

    switch (mode) {
        case UpscalerMode::Xbrz2x:
            upscale_xbrz_2x(src, w, h, dst.data());
            break;
        case UpscalerMode::Cas2x:
            upscale_cas_2x(src, w, h, dst.data());
            break;
        case UpscalerMode::Crt:
            upscale_crt_2x(src, w, h, dst.data());
            break;
        case UpscalerMode::Sharp:
        default:
            upscale_sharp_2x(src, w, h, dst.data());
            break;
    }
}

} // namespace gp2
