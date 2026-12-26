#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

namespace gp2 {

enum class AspectMode {
    Native4x3,
    Wide16x10,
    Wide16x9,
    Fill,
};

enum class ControlProfile {
    Classic, // Original GP2 keys (A=gas, Z=brake, ,/.=steer, Space=shift up)
    Arrows,  // Arrow keys (Up=gas, Down=brake, Left/Right=steer, Space=shift up)
    Wasd,    // WASD (W=gas, S=brake, A/D=steer, Space=shift up, LShift=shift down)
};

enum class UpscalerMode {
    Sharp,   // Sharp-Bilinear 2x (1280x960 crisp integer pre-scale + linear Retina fit)
    Xbrz2x,  // Edge-directed 2x anti-aliasing upscaler (smooths jagged 3D polygon edges)
    Cas2x,   // Contrast-Adaptive Sharpening 2x
    Crt,     // Retro 1996 SVGA CRT monitor scanlines + phosphor glow
    Linear,  // Standard 1x bilinear scaling
    Nearest, // Raw 1x nearest-neighbor pixels
};

struct AppConfig {
    std::filesystem::path game_dir = "Grand-Prix-II_DOS_EN_v10b";
    std::filesystem::path mod_dir; // Optional non-destructive mod overlay directory
    int window_width = 1280;
    int window_height = 720;
    bool fullscreen = false;
    bool linear_filter = true;  // Smooth scaling for widescreen/HiDPI
    bool audio_enabled = true;
    AspectMode aspect_mode = AspectMode::Native4x3;
    bool frame_blend = false;   // Optional 60 Hz temporal blending for smoother 25.6 FPS motion
    bool animated_cockpit = true; // x86GP2-style rotating MOMO wheel & 3D front tyres (F7)
    UpscalerMode upscaler = UpscalerMode::Sharp; // Retina HD upscaler (cycle with F6)
    ControlProfile controls = ControlProfile::Classic;
    float steering_deadzone = 0.08f;   // 0.0 .. 0.5
    float steering_sensitivity = 1.0f; // 0.3 .. 2.5
};

// Loads key=value pairs from gp2forArm.cfg if present; missing keys keep defaults.
AppConfig load_app_config(const std::filesystem::path& cfg_path);

} // namespace gp2
