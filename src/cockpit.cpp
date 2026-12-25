#include "cockpit.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>

namespace gp2 {

namespace {

std::filesystem::path find_cpithi_pcx(const std::filesystem::path& root) {
    if (root.empty()) return {};
    std::error_code ec;
    const char* candidates[] = {
        "BITMAPS/CPITHI.PCX",
        "bitmaps/cpithi.pcx",
        "BITMAPS/cpithi.pcx",
        "bitmaps/CPITHI.PCX",
    };
    for (const char* rel : candidates) {
        auto p = root / rel;
        if (std::filesystem::exists(p, ec)) return p;
    }
    return {};
}

uint32_t pack_rgb(int r, int g, int b) {
    r = std::clamp(r, 0, 255);
    g = std::clamp(g, 0, 255);
    b = std::clamp(b, 0, 255);
    return 0xFF000000u | (static_cast<uint32_t>(r) << 16) |
           (static_cast<uint32_t>(g) << 8) | static_cast<uint32_t>(b);
}

} // namespace

bool CockpitOverlay::load_from_game_dir(const std::filesystem::path& game_dir,
                                        const std::filesystem::path& mod_dir) {
    std::filesystem::path pcx_path = find_cpithi_pcx(mod_dir);
    if (pcx_path.empty()) {
        pcx_path = find_cpithi_pcx(game_dir);
    }
    if (pcx_path.empty()) {
        return false;
    }

    std::ifstream ifs(pcx_path, std::ios::binary | std::ios::ate);
    if (!ifs) return false;
    const auto sz = static_cast<size_t>(ifs.tellg());
    if (sz < 128 + 769) return false;
    ifs.seekg(0, std::ios::beg);
    std::vector<uint8_t> raw(sz);
    if (!ifs.read(reinterpret_cast<char*>(raw.data()), static_cast<std::streamsize>(sz))) {
        return false;
    }

    const uint16_t xmin = static_cast<uint16_t>(raw[4] | (raw[5] << 8));
    const uint16_t ymin = static_cast<uint16_t>(raw[6] | (raw[7] << 8));
    const uint16_t xmax = static_cast<uint16_t>(raw[8] | (raw[9] << 8));
    const uint16_t ymax = static_cast<uint16_t>(raw[10] | (raw[11] << 8));
    const int w = xmax - xmin + 1;
    const int h = ymax - ymin + 1;
    const uint16_t bpl = static_cast<uint16_t>(raw[66] | (raw[67] << 8));
    if (w != kW || h != kH || bpl < kW) {
        return false;
    }

    std::vector<uint8_t> decoded;
    decoded.reserve(static_cast<size_t>(bpl) * h);
    size_t pos = 128;
    const size_t end_data = (raw[sz - 769] == 0x0C) ? (sz - 769) : sz;
    while (pos < end_data && decoded.size() < static_cast<size_t>(bpl) * h) {
        uint8_t b = raw[pos++];
        if ((b & 0xC0u) == 0xC0u) {
            uint8_t cnt = b & 0x3Fu;
            if (pos >= end_data) break;
            uint8_t val = raw[pos++];
            decoded.insert(decoded.end(), cnt, val);
        } else {
            decoded.push_back(b);
        }
    }
    if (decoded.size() < static_cast<size_t>(bpl) * h) {
        return false;
    }

    cpit_pixels_.assign(kW * kH, 0);
    cpit_mask_.assign(kW * kH, 0);
    const uint8_t transparent_idx = decoded[0];

    for (int y = 0; y < kH; ++y) {
        for (int x = 0; x < kW; ++x) {
            const uint8_t idx = decoded[static_cast<size_t>(y) * bpl + x];
            cpit_pixels_[static_cast<size_t>(y) * kW + x] = idx;

            // Cockpit geometry starts below y=228; CPITHI.PCX stores HUD icon sprites in the
            // upper-right region (x > 420, y < 332), so we mirror the clean left-side mask there.
            bool is_cockpit = false;
            if (y >= 228) {
                if (x > 420 && y < 332) {
                    const uint8_t mirror_idx = decoded[static_cast<size_t>(y) * bpl + (kW - 1 - x)];
                    is_cockpit = (mirror_idx != transparent_idx);
                } else {
                    is_cockpit = (idx != transparent_idx);
                }
            }
            cpit_mask_[static_cast<size_t>(y) * kW + x] = is_cockpit ? 1 : 0;
        }
    }

    loaded_ = true;
    std::printf("[COCKPIT] Loaded %s for animated steering wheel & front tyres\n", pcx_path.c_str());
    return true;
}

bool CockpitOverlay::detect_cockpit_view(const uint8_t* vram, const uint32_t* argb_buf) const {
    if (!loaded_ || !vram || !argb_buf) return false;
    // Palette- & team-independent cockpit detection:
    // GP2's cockpit mirrors, wheel rim, and nose cowling are strictly left/right symmetric
    // around x=319.5, whereas 3D trackside/chase cameras are never symmetric across these 5 pairs.
    constexpr int pairs[5][2] = {
        {40,  350}, // Mirror bottom frame
        {25,  280}, // Mirror top frame
        {180, 430}, // Steering wheel rim left/right
        {260, 290}, // Steering wheel rim top
        {150, 345}, // Nose cowling left/right
    };
    int matches = 0;
    int non_black = 0;
    for (const auto& pt : pairs) {
        const size_t l_off = static_cast<size_t>(pt[1]) * kW + pt[0];
        const size_t r_off = static_cast<size_t>(pt[1]) * kW + (kW - 1 - pt[0]);
        if (vram[l_off] == vram[r_off]) {
            matches++;
        }
        if ((argb_buf[l_off] & 0x00FFFFFFu) != 0) {
            non_black++;
        }
    }
    return matches >= 3 && non_black >= 2;
}

void CockpitOverlay::draw_front_tyre(uint32_t* argb_buf, bool is_right,
                                     float steer, float spin_phase) const {
    // Position left & right F1 front slicks in the open gap between mirrors & nose cowling,
    // right above the front suspension wishbones!
    const float side = is_right ? 1.0f : -1.0f;
    const float yaw_shift_x = steer * 16.0f;
    const float yaw_width_scale = 1.0f + (is_right ? -steer : steer) * 0.14f;

    const float cx = (is_right ? 514.0f : 126.0f) + yaw_shift_x;
    const float cy = 312.0f + std::fabs(steer) * 3.0f;
    const float rx = 44.0f * yaw_width_scale;
    const float ry = 56.0f;

    const int x0 = std::max(0, static_cast<int>(cx - rx - 6));
    const int x1 = std::min(kW - 1, static_cast<int>(cx + rx + 6));
    const int y0 = std::max(230, static_cast<int>(cy - ry - 4));
    const int y1 = std::min(kH - 1, static_cast<int>(cy + ry + 4));

    // Steering tilts the tyre silhouette slightly in perspective
    const float tilt = steer * 0.14f;

    for (int y = y0; y <= y1; ++y) {
        const float dy = (static_cast<float>(y) - cy) / ry;
        if (dy < -1.0f || dy > 1.0f) continue;

        for (int x = x0; x <= x1; ++x) {
            const size_t off = static_cast<size_t>(y) * kW + x;
            // Strict pixel-perfect clipping behind mirrors, red cowling, and suspension wishbones!
            if (cpit_mask_[off] != 0) continue;

            const float dx = ((static_cast<float>(x) - cx) - dy * tilt * rx) / rx;
            // Super-ellipse silhouette (rounded cylindrical F1 slick profile)
            const float sx = std::fabs(dx);
            const float sy = std::fabs(dy);
            const float shape = sx * sx * sx * sx + sy * sy * sy * sy;
            if (shape > 1.0f) continue;

            // Cylindrical shading across tread width & vertical curve
            const float ny = std::sqrt(std::max(0.0f, 1.0f - dy * dy));
            const float nx = std::sqrt(std::max(0.0f, 1.0f - dx * dx));

            // Rotating rubber tread / specular band along tyre circumference
            const float theta = std::asin(std::clamp(dy, -0.99f, 0.99f)) * 5.0f + spin_phase;
            const float band = 0.5f + 0.5f * std::sin(theta * 3.0f);
            const float fine_grain = 0.5f + 0.5f * std::sin(theta * 11.0f + dx * 6.0f);

            // Inner sidewall (facing cockpit) gets subtle rim/sidewall ring + yellow Goodyear accent
            const float inner_edge = dx * (-side); // +1 on side facing cockpit
            int base_luma = static_cast<int>(22.0f + 34.0f * ny * (0.45f + 0.55f * nx) +
                                             7.0f * band * ny + 3.0f * fine_grain);

            // Subtle dark rubber shoulder bevel near outer edges
            if (shape > 0.80f) {
                base_luma = static_cast<int>(base_luma * (1.0f - (shape - 0.80f) * 2.5f));
            }

            int r = base_luma;
            int g = base_luma;
            int b = base_luma + 2;

            // Subtle sunlit top highlight on the rubber crown
            if (dy < -0.25f && dy > -0.78f && sx < 0.72f) {
                const float spec = std::pow(1.0f - std::fabs(dy + 0.52f) / 0.28f, 2.0f) * nx;
                const int boost = static_cast<int>(26.0f * spec * (0.85f + 0.15f * band));
                r += boost;
                g += boost;
                b += boost + 3;
            }

            // Faint rotating Goodyear yellow sidewall lettering hint on inner edge when turned
            if (inner_edge > 0.72f && inner_edge < 0.90f && std::fabs(dy) < 0.65f) {
                const float letter_wave = std::sin(theta * 2.0f);
                if (letter_wave > 0.65f) {
                    r = std::min(255, r + 95);
                    g = std::min(255, g + 80);
                    b = std::max(0, b - 10);
                }
            }

            argb_buf[off] = pack_rgb(r, g, b);
        }
    }
}

void CockpitOverlay::draw_rotated_wheel(uint32_t* argb_buf, float steer) const {
    // Rotate live rendered MOMO steering wheel by +-72 degrees using the game's own live palette!
    const float angle = steer * 1.25f;
    if (std::fabs(angle) < 0.01f) {
        return; // Centered: original GP2 cockpit pixel-identical
    }

    const float cos_a = std::cos(-angle);
    const float sin_a = std::sin(-angle);

    const int x0 = std::max(0, static_cast<int>(kWheelCx - kWheelOuterR));
    const int x1 = std::min(kW - 1, static_cast<int>(kWheelCx + kWheelOuterR));
    const int y0 = std::max(278, static_cast<int>(kWheelCy - kWheelOuterR));
    const int y1 = kH - 1;

    // Snapshot the live wheel bounding box from argb_buf so we rotate the exact live-palette
    // steering wheel (works with every team, track palette, and custom wheel mod!).
    const int bw = x1 - x0 + 1;
    const int bh = y1 - y0 + 1;
    std::vector<uint32_t> src_box(static_cast<size_t>(bw) * bh);
    for (int y = y0; y <= y1; ++y) {
        std::memcpy(&src_box[static_cast<size_t>(y - y0) * bw],
                    &argb_buf[static_cast<size_t>(y) * kW + x0],
                    static_cast<size_t>(bw) * sizeof(uint32_t));
    }

    // Step 1: Clear only the static T-shaped MOMO spoke area inside the wheel hole
    // (horizontal spoke y=415..454 and lower vertical spoke |x-cx|<=38, y>454)
    // so the unrotated spoke doesn't ghost behind the rotated wheel while keeping
    // the upper LCD display (y < 415) 100% untouched!
    const uint32_t dark_dash = pack_rgb(16, 17, 20);
    for (int y = 415; y <= y1; ++y) {
        const float dy = static_cast<float>(y) - kWheelCy;
        for (int x = x0; x <= x1; ++x) {
            const float dx = static_cast<float>(x) - kWheelCx;
            if (dx * dx + dy * dy < kWheelInnerR * kWheelInnerR) {
                argb_buf[static_cast<size_t>(y) * kW + x] = dark_dash;
            }
        }
    }

    // Step 2: Inverse-rotate ONLY pixels belonging to the actual wheel rim and T-shaped MOMO spoke
    for (int y = y0; y <= y1; ++y) {
        const float dy = static_cast<float>(y) - kWheelCy;
        for (int x = x0; x <= x1; ++x) {
            const float dx = static_cast<float>(x) - kWheelCx;
            const float r2 = dx * dx + dy * dy;
            if (r2 > kWheelOuterR * kWheelOuterR) continue;

            const float sx = kWheelCx + dx * cos_a - dy * sin_a;
            const float sy = kWheelCy + dx * sin_a + dy * cos_a;
            const int ix = static_cast<int>(std::lround(sx));
            const int iy = static_cast<int>(std::lround(sy));
            if (ix < x0 || ix > x1 || iy < y0 || iy > y1) continue;

            const bool is_rim = (r2 >= kWheelInnerR * kWheelInnerR);
            const bool is_horiz_spoke = (sy >= 415.0f && sy <= 454.0f && r2 < kWheelInnerR * kWheelInnerR);
            const bool is_vert_spoke = (sy > 454.0f && std::fabs(sx - kWheelCx) <= 38.0f &&
                                        r2 < kWheelInnerR * kWheelInnerR);
            if (!is_rim && !is_horiz_spoke && !is_vert_spoke) continue;

            if (cpit_pixels_[static_cast<size_t>(iy) * kW + ix] == 0) continue; // Transparent cutout

            argb_buf[static_cast<size_t>(y) * kW + x] =
                src_box[static_cast<size_t>(iy - y0) * bw + (ix - x0)];
        }
    }
}

void CockpitOverlay::apply(const uint8_t* vram, const uint32_t* pal_argb, uint32_t* argb_buf,
                           uint16_t width, uint16_t height, const DrivingTelemetry& telem) {
    (void)pal_argb;
    if (!loaded_ || !telem.in_race || width != kW || height != kH) {
        return;
    }
    if (!detect_cockpit_view(vram, argb_buf)) {
        return;
    }
    if (!logged_active_) {
        logged_active_ = true;
        std::printf("[COCKPIT] Cockpit view detected — animated MOMO wheel & front tyres active!\n");
    }

    const auto now = std::chrono::steady_clock::now();
    float dt = 1.0f / 60.0f;
    if (has_last_update_) {
        dt = std::clamp(std::chrono::duration<float>(now - last_update_).count(), 0.001f, 0.05f);
    }
    last_update_ = now;
    has_last_update_ = true;

    // Smooth steering response (natural feel for both digital keyboard and analog wheel/stick)
    const float steer_rate = (std::fabs(telem.steer_target) > 0.01f) ? 8.5f : 11.0f;
    smooth_steer_ += (telem.steer_target - smooth_steer_) * std::min(1.0f, dt * steer_rate);

    // Smooth tyre spin speed driven by throttle/brake
    if (telem.throttle) {
        sim_speed_ = std::min(1.0f, sim_speed_ + dt * 0.45f);
    } else if (telem.brake) {
        sim_speed_ = std::max(0.0f, sim_speed_ - dt * 1.15f);
    } else {
        sim_speed_ = std::max(0.0f, sim_speed_ - dt * 0.14f);
    }
    tyre_phase_ = std::fmod(tyre_phase_ + dt * (1.5f + sim_speed_ * 26.0f), 62.83185f);

    // Draw cleanly masked rotated MOMO steering wheel (2D fake tyres disabled — real 3D wheels belong in GP2's 3D engine)
    draw_rotated_wheel(argb_buf, smooth_steer_);
}

} // namespace gp2
