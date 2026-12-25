#include "config.hpp"
#include "le_loader.hpp"
#include "vm.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>

int main(int argc, char** argv) {
    try {
        gp2::AppConfig app_cfg = gp2::load_app_config("gp2forArm.cfg");

        gp2::VmConfig cfg;
        cfg.game_dir = app_cfg.game_dir;
        cfg.window_width = app_cfg.window_width;
        cfg.window_height = app_cfg.window_height;
        cfg.fullscreen = app_cfg.fullscreen;
        cfg.linear_filter = app_cfg.linear_filter;
        cfg.aspect_mode = app_cfg.aspect_mode;
        cfg.frame_blend = app_cfg.frame_blend;
        cfg.audio_enabled = app_cfg.audio_enabled;

        for (int i = 1; i < argc; ++i) {
            if (std::strcmp(argv[i], "--headless") == 0) {
                cfg.headless = true;
            } else if (std::strcmp(argv[i], "--fullscreen") == 0) {
                cfg.fullscreen = true;
            } else if (std::strcmp(argv[i], "--no-audio") == 0) {
                cfg.audio_enabled = false;
            } else if (std::strcmp(argv[i], "--trace-io") == 0) {
                cfg.trace_io = true;
            } else if (std::strcmp(argv[i], "--max-insns") == 0 && i + 1 < argc) {
                cfg.max_instructions = std::strtoull(argv[++i], nullptr, 10);
            } else if (std::strcmp(argv[i], "--dump-frame") == 0 && i + 1 < argc) {
                cfg.dump_frame_path = argv[++i];
            } else if (argv[i][0] != '-') {
                cfg.game_dir = argv[i];
            }
        }

        std::filesystem::path exe_path = cfg.game_dir / "GP2.EXE";
        if (!std::filesystem::exists(exe_path)) {
            exe_path = cfg.game_dir / "gp2.exe";
        }
        if (!std::filesystem::exists(exe_path)) {
            std::fprintf(stderr, "Error: Could not find GP2.EXE in '%s'\n", cfg.game_dir.c_str());
            std::fprintf(stderr,
                         "Usage: %s [path/to/gp2/dir] [--fullscreen] [--no-audio] [--headless] [--max-insns N]\n",
                         argv[0]);
            return 1;
        }

        std::printf("[gp2forArm] Loading %s...\n", exe_path.c_str());
        gp2::LeImage image = gp2::load_le_executable(exe_path);

        std::printf("[LE] Header @ 0x%x | Pages: %u (%u B) | Relocations applied: %u\n",
                    image.le_header_offset, image.num_pages, image.page_size,
                    image.relocations_applied);

        gp2::Gp2Vm vm(cfg);
        vm.load_image(image);
        vm.run();
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "[FATAL] %s\n", e.what());
        return 1;
    }
}
