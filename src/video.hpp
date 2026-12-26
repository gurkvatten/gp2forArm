#pragma once

#include "cockpit.hpp"
#include "config.hpp"
#include "upscaler.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <vector>
#include <SDL.h>
#include <unicorn/unicorn.h>

namespace gp2 {

struct VideoConfig {
    bool headless = false;
    int window_width = 1280;
    int window_height = 720;
    bool fullscreen = false;
    bool linear_filter = true;
    AspectMode aspect_mode = AspectMode::Native4x3;
    bool frame_blend = false;
    bool animated_cockpit = true;
    UpscalerMode upscaler = UpscalerMode::Sharp;
    std::filesystem::path game_dir;
    std::filesystem::path mod_dir;
    uint8_t* vga_window_ptr = nullptr; // Direct host pointer to 0xA0000 (64 KB) when mapped via uc_mem_map_ptr
};

class VideoSystem {
public:
    explicit VideoSystem(uc_engine* uc, VideoConfig cfg = {});
    ~VideoSystem();

    VideoSystem(const VideoSystem&) = delete;
    VideoSystem& operator=(const VideoSystem&) = delete;

    // Live display controls (called on macOS main thread)
    void toggle_fullscreen();
    AspectMode cycle_aspect_mode();
    void toggle_frame_blend();
    bool toggle_animated_cockpit();
    UpscalerMode cycle_upscaler();
    AspectMode aspect_mode() const { return aspect_mode_; }

    // Mode management
    void set_vga_mode(uint8_t mode);
    void set_vesa_mode(uint16_t mode);
    uint8_t vga_mode() const { return vga_mode_; }
    uint16_t vesa_mode() const { return vesa_mode_; }
    uint16_t width() const { return width_; }
    uint16_t height() const { return height_; }

    // VESA 64 KB banked window at 0xA0000
    void set_vesa_bank(uint16_t bank);
    uint16_t vesa_bank() const { return current_bank_; }

    // VGA DAC palette (6-bit RGB components 0..63)
    void dac_set_read_index(uint8_t idx);
    void dac_set_write_index(uint8_t idx);
    void dac_write_data(uint8_t val);
    uint8_t dac_read_data();
    void set_palette_entry_6bit(uint8_t idx, uint8_t r6, uint8_t g6, uint8_t b6);

    // Flush active 0xA0000 bank into backing VRAM (called on CPU thread)
    void flush_active_bank();
    // Publish a thread-safe snapshot of VRAM + palette for the main SDL2 render thread
    void publish_frame();
    // Present the latest published snapshot to the SDL2 window (called on macOS main thread)
    void present(const DrivingTelemetry& telem = {});

    // Save current framebuffer as a PPM image (useful for headless testing/debugging)
    bool save_ppm(const char* path);

private:
    void ensure_window_and_texture();
    void update_window_title();
    SDL_Rect compute_dest_rect() const;
    static uint32_t rgb6_to_argb(uint8_t r6, uint8_t g6, uint8_t b6);

    static constexpr uint32_t kVgaWinAddr = 0x000A0000;
    static constexpr uint32_t kBankSize   = 65536;
    static constexpr uint32_t kVramSize   = 1024 * 1024; // 1 MB (16 banks of 64 KB)

    uc_engine* uc_ = nullptr;
    VideoConfig cfg_{};
    bool headless_ = false;
    bool is_fullscreen_ = false;
    AspectMode aspect_mode_ = AspectMode::Native4x3;
    bool frame_blend_ = false;
    bool animated_cockpit_ = true;
    UpscalerMode upscaler_mode_ = UpscalerMode::Sharp;
    bool force_reupload_ = false;
    CockpitOverlay cockpit_;

    uint8_t vga_mode_ = 0x03;
    uint16_t vesa_mode_ = 0x0003;
    uint16_t width_ = 640;
    uint16_t height_ = 480;
    uint16_t current_bank_ = 0;

    std::vector<uint8_t> vram_;
    std::vector<uint32_t> argb_buf_;
    std::vector<uint32_t> prev_argb_buf_;
    std::vector<uint32_t> blend_argb_buf_;
    std::vector<uint32_t> composited_buf_;
    std::vector<uint32_t> upscaled_buf_;

    // Frame rate & temporal blending tracking (main thread)
    std::chrono::steady_clock::time_point last_new_frame_time_;
    std::chrono::steady_clock::time_point last_present_time_;
    std::chrono::steady_clock::time_point last_title_update_;
    float measured_fps_ = 0.0f;
    uint32_t frames_in_window_ = 0;
    uint64_t last_frame_hash_ = 0;

    // Double-buffered snapshot shared with main SDL2 render thread
    mutable std::mutex frame_mtx_;
    std::vector<uint8_t> front_vram_;
    std::vector<uint8_t> present_vram_; // Swapped in O(1) so frame_mtx_ is held for nanoseconds
    std::array<uint32_t, 256> front_pal_{};
    std::array<uint32_t, 256> present_pal_{};
    uint16_t front_w_ = 640;
    uint16_t front_h_ = 480;
    bool front_dirty_ = false;

    // 256-entry 6-bit RGB palette + precomputed ARGB8888 LUT
    std::array<uint8_t, 256 * 3> pal6_{};
    std::array<uint32_t, 256> pal_argb_{};
    uint8_t dac_write_idx_ = 0;
    uint8_t dac_write_comp_ = 0;
    uint8_t dac_read_idx_ = 0;
    uint8_t dac_read_comp_ = 0;

    SDL_Window* window_ = nullptr;
    SDL_Renderer* renderer_ = nullptr;
    SDL_Texture* texture_ = nullptr;
    uint16_t tex_w_ = 0;
    uint16_t tex_h_ = 0;
};

} // namespace gp2
