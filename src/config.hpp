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

struct AppConfig {
    std::filesystem::path game_dir = "Grand-Prix-II_DOS_EN_v10b";
    int window_width = 1280;
    int window_height = 720;
    bool fullscreen = false;
    bool linear_filter = true;  // Smooth scaling for widescreen/HiDPI
    bool audio_enabled = true;
    AspectMode aspect_mode = AspectMode::Native4x3;
    bool frame_blend = false;   // Optional 60 Hz temporal blending for smoother 25.6 FPS motion
};

// Loads key=value pairs from gp2forArm.cfg if present; missing keys keep defaults.
AppConfig load_app_config(const std::filesystem::path& cfg_path);

} // namespace gp2
