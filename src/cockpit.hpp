#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <vector>

namespace gp2 {

struct DrivingTelemetry {
    float steer_target = 0.0f; // -1.0 (full left) .. +1.0 (full right)
    bool throttle = false;
    bool brake = false;
    bool in_race = false;
};

// Renders x86GP2-style animated cockpit enhancements on top of SVGA 640x480 cockpit view:
// 1. Rotating original MOMO steering wheel extracted from CPITHI.PCX
// 2. Visible turning & spinning F1 front tyres clipped cleanly behind mirrors/cowling/wishbones
class CockpitOverlay {
public:
    CockpitOverlay() = default;

    // Loads CPITHI.PCX from mod_dir (if present) or game_dir to extract cockpit mask & wheel
    bool load_from_game_dir(const std::filesystem::path& game_dir,
                            const std::filesystem::path& mod_dir = {});

    bool is_loaded() const { return loaded_; }

    // Advances smooth steering & tyre spin physics and composites onto 640x480 ARGB buffer
    void apply(const uint8_t* vram, const uint32_t* pal_argb, uint32_t* argb_buf,
               uint16_t width, uint16_t height, const DrivingTelemetry& telem);

private:
    bool detect_cockpit_view(const uint8_t* vram, const uint32_t* argb_buf) const;
    void draw_front_tyre(uint32_t* argb_buf, bool is_right, float steer, float spin_phase) const;
    void draw_rotated_wheel(uint32_t* argb_buf, float steer) const;

    static constexpr int kW = 640;
    static constexpr int kH = 480;
    static constexpr float kWheelCx = 319.5f;
    static constexpr float kWheelCy = 432.0f;
    static constexpr float kWheelOuterR = 147.0f;
    static constexpr float kWheelInnerR = 117.5f;

    bool loaded_ = false;
    bool logged_active_ = false;
    std::vector<uint8_t> cpit_pixels_; // Decoded 640x480 CPITHI.PCX indices
    std::vector<uint8_t> cpit_mask_;   // 1 = opaque cockpit/mirror/cowling, 0 = transparent 3D world

    // Smooth animation state (updated at 60 Hz on render thread)
    float smooth_steer_ = 0.0f;  // -1.0 .. +1.0
    float sim_speed_ = 0.0f;     // 0.0 .. 1.0 (normalized ~0..320 km/h)
    float tyre_phase_ = 0.0f;    // Continuous rotation phase in radians
    std::chrono::steady_clock::time_point last_update_{};
    bool has_last_update_ = false;
};

} // namespace gp2
