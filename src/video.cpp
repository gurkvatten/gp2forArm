#include "video.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace gp2 {

VideoSystem::VideoSystem(uc_engine* uc, VideoConfig cfg)
    : uc_(uc),
      cfg_(cfg),
      headless_(cfg.headless),
      is_fullscreen_(cfg.fullscreen),
      aspect_mode_(cfg.aspect_mode),
      frame_blend_(cfg.frame_blend),
      animated_cockpit_(cfg.animated_cockpit),
      upscaler_mode_(cfg.upscaler),
      vram_(kVramSize, 0),
      last_new_frame_time_(std::chrono::steady_clock::now()),
      last_present_time_(std::chrono::steady_clock::now()),
      last_title_update_(std::chrono::steady_clock::now()) {
    // Initialize default grayscale palette so pixels are visible even before DAC writes
    for (int i = 0; i < 256; ++i) {
        uint8_t c6 = static_cast<uint8_t>(i >> 2);
        set_palette_entry_6bit(static_cast<uint8_t>(i), c6, c6, c6);
    }

    if (!headless_) {
        if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS) != 0) {
            std::fprintf(stderr, "[SDL] SDL_Init failed: %s (falling back to headless)\n",
                         SDL_GetError());
            headless_ = true;
        }
        if (!cfg_.game_dir.empty()) {
            cockpit_.load_from_game_dir(cfg_.game_dir, cfg_.mod_dir);
        }
    }
}

void VideoSystem::toggle_fullscreen() {
    if (!window_) return;
    is_fullscreen_ = !is_fullscreen_;
    SDL_SetWindowFullscreen(window_, is_fullscreen_ ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
}

AspectMode VideoSystem::cycle_aspect_mode() {
    switch (aspect_mode_) {
        case AspectMode::Native4x3: aspect_mode_ = AspectMode::Wide16x10; break;
        case AspectMode::Wide16x10: aspect_mode_ = AspectMode::Wide16x9; break;
        case AspectMode::Wide16x9:  aspect_mode_ = AspectMode::Fill; break;
        case AspectMode::Fill:      aspect_mode_ = AspectMode::Native4x3; break;
    }
    update_window_title();
    return aspect_mode_;
}

void VideoSystem::toggle_frame_blend() {
    frame_blend_ = !frame_blend_;
    update_window_title();
}

bool VideoSystem::toggle_animated_cockpit() {
    animated_cockpit_ = !animated_cockpit_;
    force_reupload_ = true;
    std::printf("[COCKPIT] Animated wheel & 3D front tyres: %s\n", animated_cockpit_ ? "ON" : "OFF");
    update_window_title();
    return animated_cockpit_;
}

UpscalerMode VideoSystem::cycle_upscaler() {
    switch (upscaler_mode_) {
        case UpscalerMode::Sharp:   upscaler_mode_ = UpscalerMode::Xbrz2x; break;
        case UpscalerMode::Xbrz2x:  upscaler_mode_ = UpscalerMode::Cas2x; break;
        case UpscalerMode::Cas2x:   upscaler_mode_ = UpscalerMode::Crt; break;
        case UpscalerMode::Crt:     upscaler_mode_ = UpscalerMode::Linear; break;
        case UpscalerMode::Linear:  upscaler_mode_ = UpscalerMode::Nearest; break;
        case UpscalerMode::Nearest: upscaler_mode_ = UpscalerMode::Sharp; break;
    }
    force_reupload_ = true;
    std::printf("[VIDEO] Upscaler mode: %s\n", FrameUpscaler::mode_name(upscaler_mode_));
    update_window_title();
    return upscaler_mode_;
}

void VideoSystem::update_window_title() {
    if (!window_) return;
    const char* aspect_str = "4:3";
    switch (aspect_mode_) {
        case AspectMode::Native4x3: aspect_str = "4:3"; break;
        case AspectMode::Wide16x10: aspect_str = "16:10"; break;
        case AspectMode::Wide16x9:  aspect_str = "16:9"; break;
        case AspectMode::Fill:      aspect_str = "Fill"; break;
    }
    char title[192];
    std::snprintf(title, sizeof(title),
                  "gp2forArm — Grand Prix 2 | %ux%u (%s) | %.1f FPS | %s%s%s",
                  width_, height_, FrameUpscaler::mode_name(upscaler_mode_),
                  measured_fps_, aspect_str,
                  frame_blend_ ? " | Blend" : "",
                  (animated_cockpit_ && cockpit_.is_loaded()) ? " | Cockpit" : "");
    SDL_SetWindowTitle(window_, title);
}

SDL_Rect VideoSystem::compute_dest_rect() const {
    int out_w = 0, out_h = 0;
    SDL_GetRendererOutputSize(renderer_, &out_w, &out_h);
    if (out_w <= 0 || out_h <= 0) {
        return {0, 0, cfg_.window_width, cfg_.window_height};
    }
    if (aspect_mode_ == AspectMode::Fill) {
        return {0, 0, out_w, out_h};
    }
    double target_aspect = 4.0 / 3.0;
    if (aspect_mode_ == AspectMode::Wide16x10) target_aspect = 16.0 / 10.0;
    else if (aspect_mode_ == AspectMode::Wide16x9) target_aspect = 16.0 / 9.0;

    const double out_aspect = static_cast<double>(out_w) / static_cast<double>(out_h);
    SDL_Rect dst{};
    if (out_aspect > target_aspect) {
        dst.h = out_h;
        dst.w = static_cast<int>(out_h * target_aspect + 0.5);
        dst.x = (out_w - dst.w) / 2;
        dst.y = 0;
    } else {
        dst.w = out_w;
        dst.h = static_cast<int>(out_w / target_aspect + 0.5);
        dst.x = 0;
        dst.y = (out_h - dst.h) / 2;
    }
    return dst;
}

VideoSystem::~VideoSystem() {
    if (texture_) SDL_DestroyTexture(texture_);
    if (renderer_) SDL_DestroyRenderer(renderer_);
    if (window_) SDL_DestroyWindow(window_);
    if (!headless_) {
        SDL_Quit();
    }
}

uint32_t VideoSystem::rgb6_to_argb(uint8_t r6, uint8_t g6, uint8_t b6) {
    uint8_t r = static_cast<uint8_t>(((r6 & 0x3F) << 2) | ((r6 & 0x3F) >> 4));
    uint8_t g = static_cast<uint8_t>(((g6 & 0x3F) << 2) | ((g6 & 0x3F) >> 4));
    uint8_t b = static_cast<uint8_t>(((b6 & 0x3F) << 2) | ((b6 & 0x3F) >> 4));
    return 0xFF000000u | (static_cast<uint32_t>(r) << 16) |
           (static_cast<uint32_t>(g) << 8) | static_cast<uint32_t>(b);
}

void VideoSystem::set_palette_entry_6bit(uint8_t idx, uint8_t r6, uint8_t g6, uint8_t b6) {
    pal6_[idx * 3 + 0] = r6 & 0x3F;
    pal6_[idx * 3 + 1] = g6 & 0x3F;
    pal6_[idx * 3 + 2] = b6 & 0x3F;
    pal_argb_[idx] = rgb6_to_argb(r6, g6, b6);
}

void VideoSystem::dac_set_read_index(uint8_t idx) {
    dac_read_idx_ = idx;
    dac_read_comp_ = 0;
}

void VideoSystem::dac_set_write_index(uint8_t idx) {
    dac_write_idx_ = idx;
    dac_write_comp_ = 0;
}

void VideoSystem::dac_write_data(uint8_t val) {
    pal6_[dac_write_idx_ * 3 + dac_write_comp_] = val & 0x3F;
    dac_write_comp_++;
    if (dac_write_comp_ >= 3) {
        pal_argb_[dac_write_idx_] = rgb6_to_argb(
            pal6_[dac_write_idx_ * 3 + 0],
            pal6_[dac_write_idx_ * 3 + 1],
            pal6_[dac_write_idx_ * 3 + 2]);
        dac_write_comp_ = 0;
        dac_write_idx_ = static_cast<uint8_t>(dac_write_idx_ + 1);
    }
}

uint8_t VideoSystem::dac_read_data() {
    uint8_t val = pal6_[dac_read_idx_ * 3 + dac_read_comp_];
    dac_read_comp_++;
    if (dac_read_comp_ >= 3) {
        dac_read_comp_ = 0;
        dac_read_idx_ = static_cast<uint8_t>(dac_read_idx_ + 1);
    }
    return val;
}

void VideoSystem::set_vga_mode(uint8_t mode) {
    vga_mode_ = mode & 0x7F;
    vesa_mode_ = vga_mode_;
    current_bank_ = 0;
    std::fill(vram_.begin(), vram_.end(), 0);
    std::vector<uint8_t> zeros(kBankSize, 0);
    uc_mem_write(uc_, kVgaWinAddr, zeros.data(), zeros.size());

    if (vga_mode_ == 0x13) {
        width_ = 320;
        height_ = 200;
    } else {
        width_ = 640;
        height_ = 480;
    }
    std::printf("[VIDEO] VGA mode 0x%02x (%ux%u)\n", vga_mode_, width_, height_);
}

void VideoSystem::set_vesa_mode(uint16_t mode) {
    vesa_mode_ = mode & 0x7FFF;
    current_bank_ = 0;
    std::fill(vram_.begin(), vram_.end(), 0);
    std::vector<uint8_t> zeros(kBankSize, 0);
    uc_mem_write(uc_, kVgaWinAddr, zeros.data(), zeros.size());

    if (vesa_mode_ == 0x0100) {
        width_ = 640;
        height_ = 400;
    } else if (vesa_mode_ == 0x0101) {
        width_ = 640;
        height_ = 480;
    } else if (vesa_mode_ == 0x0013) {
        width_ = 320;
        height_ = 200;
    } else {
        width_ = 640;
        height_ = 480;
    }
    std::printf("[VIDEO] VESA mode 0x%04x (%ux%u)\n", vesa_mode_, width_, height_);
}

void VideoSystem::flush_active_bank() {
    const uint32_t offset = static_cast<uint32_t>(current_bank_) * kBankSize;
    if (offset + kBankSize <= vram_.size()) {
        if (cfg_.vga_window_ptr) {
            std::memcpy(vram_.data() + offset, cfg_.vga_window_ptr, kBankSize);
        } else {
            uc_mem_read(uc_, kVgaWinAddr, vram_.data() + offset, kBankSize);
        }
    }
}

void VideoSystem::set_vesa_bank(uint16_t bank) {
    if (bank == current_bank_) return;
    // Save outgoing 64 KB bank from 0xA0000 window into backing VRAM
    flush_active_bank();
    current_bank_ = bank;
    // Load incoming 64 KB bank into 0xA0000 window
    const uint32_t offset = static_cast<uint32_t>(current_bank_) * kBankSize;
    if (offset + kBankSize <= vram_.size()) {
        if (cfg_.vga_window_ptr) {
            std::memcpy(cfg_.vga_window_ptr, vram_.data() + offset, kBankSize);
        } else {
            uc_mem_write(uc_, kVgaWinAddr, vram_.data() + offset, kBankSize);
        }
    }
}

void VideoSystem::ensure_window_and_texture() {
    if (headless_) return;

    if (!window_) {
        uint32_t win_flags = SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI;
        if (is_fullscreen_) {
            win_flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;
        }
        window_ = SDL_CreateWindow(
            "gp2forArm — Grand Prix 2",
            SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
            cfg_.window_width, cfg_.window_height,
            win_flags);
        if (!window_) {
            std::fprintf(stderr, "[SDL] SDL_CreateWindow failed: %s\n", SDL_GetError());
            headless_ = true;
            return;
        }
        renderer_ = SDL_CreateRenderer(window_, -1, SDL_RENDERER_ACCELERATED);
        if (!renderer_) {
            renderer_ = SDL_CreateRenderer(window_, -1, SDL_RENDERER_SOFTWARE);
        }
        SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, cfg_.linear_filter ? "1" : "0");
        SDL_ShowCursor(SDL_DISABLE);
    }

    if (!texture_ || tex_w_ != width_ || tex_h_ != height_) {
        if (texture_) SDL_DestroyTexture(texture_);
        texture_ = SDL_CreateTexture(
            renderer_, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING,
            width_, height_);
        tex_w_ = width_;
        tex_h_ = height_;
    }
}

void VideoSystem::publish_frame() {
    flush_active_bank();
    const size_t num_pixels = static_cast<size_t>(width_) * height_;
    std::lock_guard<std::mutex> lock(frame_mtx_);
    front_vram_.resize(num_pixels);
    std::memcpy(front_vram_.data(), vram_.data(), num_pixels);
    front_pal_ = pal_argb_;
    front_w_ = width_;
    front_h_ = height_;
    front_dirty_ = true;
}

void VideoSystem::present(const DrivingTelemetry& telem) {
    if (headless_) return;

    const auto now = std::chrono::steady_clock::now();
    uint16_t w = front_w_ ? front_w_ : 640;
    uint16_t h = front_h_ ? front_h_ : 480;
    bool got_snapshot = false;

    {
        std::lock_guard<std::mutex> lock(frame_mtx_);
        if (front_dirty_) {
            got_snapshot = true;
            w = front_w_;
            h = front_h_;
            present_vram_.swap(front_vram_);
            present_pal_ = front_pal_;
            front_dirty_ = false;
        }
    }

    if (got_snapshot) {
        const size_t num_pixels = static_cast<size_t>(w) * h;
        // Quick sparse hash to detect when GP2 actually produced a new rendered frame
        uint64_t hash = (static_cast<uint64_t>(w) << 16) | h;
        const uint8_t* src = present_vram_.data();
        const size_t step = std::max<size_t>(num_pixels / 512, 1);
        for (size_t i = 0; i < num_pixels; i += step) {
            hash = (hash * 1315423911ULL) ^ src[i];
        }

        if (hash != last_frame_hash_ || argb_buf_.size() != num_pixels) {
            if (argb_buf_.size() == num_pixels) {
                prev_argb_buf_.swap(argb_buf_);
            }
            last_frame_hash_ = hash;
            last_new_frame_time_ = now;
            frames_in_window_++;
        }

        argb_buf_.resize(num_pixels);
        const uint32_t* pal = present_pal_.data();
        uint32_t* dst = argb_buf_.data();
        for (size_t i = 0; i < num_pixels; ++i) {
            dst[i] = pal[src[i]];
        }
        if (prev_argb_buf_.size() != num_pixels) {
            prev_argb_buf_ = argb_buf_;
        }
    }

    const bool live_cockpit = animated_cockpit_ && cockpit_.is_loaded() &&
                              telem.in_race && w == 640 && h == 480;
    const bool forced = force_reupload_;
    force_reupload_ = false;
    if (!got_snapshot && !frame_blend_ && !forced) {
        if (!live_cockpit) return;
        const auto since_present =
            std::chrono::duration_cast<std::chrono::milliseconds>(now - last_present_time_).count();
        if (since_present < 16) return;
    }
    if (argb_buf_.empty()) return;

    if (!window_) {
        ensure_window_and_texture();
    }
    if (!renderer_) return;

    const uint32_t* upload_ptr = argb_buf_.data();
    if (frame_blend_ && prev_argb_buf_.size() == argb_buf_.size()) {
        // Blend smoothly over GP2's ~39 ms frame interval (25.6 FPS)
        const int64_t age_ms =
            std::chrono::duration_cast<std::chrono::milliseconds>(now - last_new_frame_time_).count();
        const uint32_t alpha = static_cast<uint32_t>(std::clamp<int64_t>(age_ms * 255 / 35, 64, 255));
        if (alpha < 250) {
            const uint32_t inv = 255 - alpha;
            const size_t n = argb_buf_.size();
            blend_argb_buf_.resize(n);
            const uint32_t* p0 = prev_argb_buf_.data();
            const uint32_t* p1 = argb_buf_.data();
            uint32_t* out = blend_argb_buf_.data();
            for (size_t i = 0; i < n; ++i) {
                const uint32_t c0 = p0[i];
                const uint32_t c1 = p1[i];
                const uint32_t rb = (((c0 & 0x00FF00FFu) * inv + (c1 & 0x00FF00FFu) * alpha) >> 8) & 0x00FF00FFu;
                const uint32_t g  = (((c0 & 0x0000FF00u) * inv + (c1 & 0x0000FF00u) * alpha) >> 8) & 0x0000FF00u;
                out[i] = 0xFF000000u | rb | g;
            }
            upload_ptr = blend_argb_buf_.data();
        }
    }

    if (live_cockpit && present_vram_.size() == argb_buf_.size()) {
        composited_buf_.resize(argb_buf_.size());
        std::memcpy(composited_buf_.data(), upload_ptr, argb_buf_.size() * sizeof(uint32_t));
        cockpit_.apply(present_vram_.data(), present_pal_.data(), composited_buf_.data(),
                       w, h, telem);
        upload_ptr = composited_buf_.data();
    }

    uint16_t out_w = w;
    uint16_t out_h = h;
    if (FrameUpscaler::uses_2x_buffer(upscaler_mode_)) {
        FrameUpscaler::upscale_2x(upscaler_mode_, upload_ptr, w, h, upscaled_buf_, out_w, out_h);
        upload_ptr = upscaled_buf_.data();
    }

    if (!texture_ || tex_w_ != out_w || tex_h_ != out_h) {
        if (texture_) SDL_DestroyTexture(texture_);
        texture_ = SDL_CreateTexture(
            renderer_, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, out_w, out_h);
        tex_w_ = out_w;
        tex_h_ = out_h;
    }
    if (!texture_) return;

    SDL_SetTextureScaleMode(
        texture_,
        (upscaler_mode_ == UpscalerMode::Nearest) ? SDL_ScaleModeNearest : SDL_ScaleModeLinear);

    last_present_time_ = now;
    SDL_UpdateTexture(texture_, nullptr, upload_ptr, static_cast<int>(out_w * 4));
    SDL_SetRenderDrawColor(renderer_, 0, 0, 0, 255);
    SDL_RenderClear(renderer_);
    SDL_Rect dst = compute_dest_rect();
    SDL_RenderCopy(renderer_, texture_, nullptr, &dst);
    SDL_RenderPresent(renderer_);

    // Update FPS & mode in window title every 500 ms
    const int64_t title_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(now - last_title_update_).count();
    if (title_ms >= 500) {
        measured_fps_ = static_cast<float>(frames_in_window_) * 1000.0f / static_cast<float>(title_ms);
        frames_in_window_ = 0;
        last_title_update_ = now;
        update_window_title();
    }
}

bool VideoSystem::save_ppm(const char* path) {
    flush_active_bank();
    std::FILE* fp = std::fopen(path, "wb");
    if (!fp) return false;
    std::fprintf(fp, "P6\n%u %u\n255\n", width_, height_);
    const size_t num_pixels = static_cast<size_t>(width_) * height_;
    for (size_t i = 0; i < num_pixels; ++i) {
        const uint32_t c = pal_argb_[vram_[i]];
        uint8_t rgb[3] = {
            static_cast<uint8_t>((c >> 16) & 0xFF),
            static_cast<uint8_t>((c >> 8) & 0xFF),
            static_cast<uint8_t>(c & 0xFF),
        };
        std::fwrite(rgb, 1, 3, fp);
    }
    std::fclose(fp);
    return true;
}

} // namespace gp2
