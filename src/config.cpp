#include "config.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <fstream>

namespace gp2 {

namespace {

std::string trim(std::string s) {
    auto not_space = [](unsigned char c) { return !std::isspace(c); };
    s.erase(s.begin(), std::find_if(s.begin(), s.end(), not_space));
    s.erase(std::find_if(s.rbegin(), s.rend(), not_space).base(), s.end());
    return s;
}

std::string to_lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

bool parse_bool(const std::string& val) {
    const std::string v = to_lower(val);
    return (v == "1" || v == "true" || v == "yes" || v == "on");
}

} // namespace

AppConfig load_app_config(const std::filesystem::path& cfg_path) {
    AppConfig cfg;
    std::ifstream ifs(cfg_path);
    if (!ifs) {
        return cfg;
    }

    std::string line;
    while (std::getline(ifs, line)) {
        // Strip comments (# or ;)
        size_t comment = line.find_first_of("#;");
        if (comment != std::string::npos) {
            line = line.substr(0, comment);
        }
        line = trim(line);
        if (line.empty()) continue;

        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;

        const std::string key = to_lower(trim(line.substr(0, eq)));
        const std::string val = trim(line.substr(eq + 1));

        if (key == "gp2_dir" && !val.empty()) {
            cfg.game_dir = val;
        } else if (key == "mod_dir" && !val.empty()) {
            cfg.mod_dir = val;
        } else if (key == "window_width") {
            cfg.window_width = std::clamp(std::atoi(val.c_str()), 320, 3840);
        } else if (key == "window_height") {
            cfg.window_height = std::clamp(std::atoi(val.c_str()), 200, 2160);
        } else if (key == "fullscreen") {
            cfg.fullscreen = parse_bool(val);
        } else if (key == "linear_filter") {
            cfg.linear_filter = parse_bool(val);
        } else if (key == "audio_enabled") {
            cfg.audio_enabled = parse_bool(val);
        } else if (key == "aspect_mode") {
            const std::string v = to_lower(val);
            if (v == "16:9" || v == "16x9") cfg.aspect_mode = AspectMode::Wide16x9;
            else if (v == "16:10" || v == "16x10") cfg.aspect_mode = AspectMode::Wide16x10;
            else if (v == "fill" || v == "stretch") cfg.aspect_mode = AspectMode::Fill;
            else cfg.aspect_mode = AspectMode::Native4x3;
        } else if (key == "frame_blend") {
            cfg.frame_blend = parse_bool(val);
        } else if (key == "animated_cockpit") {
            cfg.animated_cockpit = parse_bool(val);
        } else if (key == "upscaler") {
            const std::string v = to_lower(val);
            if (v == "xbrz" || v == "xbrz2x") cfg.upscaler = UpscalerMode::Xbrz2x;
            else if (v == "cas" || v == "cas2x") cfg.upscaler = UpscalerMode::Cas2x;
            else if (v == "crt") cfg.upscaler = UpscalerMode::Crt;
            else if (v == "linear") cfg.upscaler = UpscalerMode::Linear;
            else if (v == "nearest") cfg.upscaler = UpscalerMode::Nearest;
            else cfg.upscaler = UpscalerMode::Sharp;
        } else if (key == "controls") {
            const std::string v = to_lower(val);
            if (v == "arrows") cfg.controls = ControlProfile::Arrows;
            else if (v == "wasd") cfg.controls = ControlProfile::Wasd;
            else cfg.controls = ControlProfile::Classic;
        } else if (key == "steering_deadzone") {
            cfg.steering_deadzone = std::clamp(std::strtof(val.c_str(), nullptr), 0.0f, 0.5f);
        } else if (key == "steering_sensitivity") {
            cfg.steering_sensitivity = std::clamp(std::strtof(val.c_str(), nullptr), 0.3f, 2.5f);
        }
    }

    std::printf("[CFG] Loaded %s (gp2_dir='%s', %dx%d, fullscreen=%d, audio=%d)\n",
                cfg_path.c_str(), cfg.game_dir.c_str(),
                cfg.window_width, cfg.window_height,
                cfg.fullscreen ? 1 : 0, cfg.audio_enabled ? 1 : 0);
    return cfg;
}

} // namespace gp2
