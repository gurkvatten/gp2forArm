#include "video.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace gp2 {

VideoSystem::VideoSystem(uc_engine* uc, bool headless)
    : uc_(uc), headless_(headless), vram_(kVramSize, 0) {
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
    }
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
        uc_mem_read(uc_, kVgaWinAddr, vram_.data() + offset, kBankSize);
    }
}

void VideoSystem::set_vesa_bank(uint16_t bank) {
    if (bank == current_bank_) return;
    // Save outgoing 64 KB bank from Unicorn's 0xA0000 window into backing VRAM
    flush_active_bank();
    current_bank_ = bank;
    // Load incoming 64 KB bank into Unicorn's 0xA0000 window
    const uint32_t offset = static_cast<uint32_t>(current_bank_) * kBankSize;
    if (offset + kBankSize <= vram_.size()) {
        uc_mem_write(uc_, kVgaWinAddr, vram_.data() + offset, kBankSize);
    }
}

void VideoSystem::ensure_window_and_texture() {
    if (headless_) return;

    if (!window_) {
        window_ = SDL_CreateWindow(
            "gp2forArm — Grand Prix 2",
            SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
            960, 720,
            SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
        if (!window_) {
            std::fprintf(stderr, "[SDL] SDL_CreateWindow failed: %s\n", SDL_GetError());
            headless_ = true;
            return;
        }
        renderer_ = SDL_CreateRenderer(window_, -1, SDL_RENDERER_ACCELERATED);
        if (!renderer_) {
            renderer_ = SDL_CreateRenderer(window_, -1, SDL_RENDERER_SOFTWARE);
        }
        SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "0");
        SDL_ShowCursor(SDL_DISABLE);
    }

    if (!texture_ || tex_w_ != width_ || tex_h_ != height_) {
        if (texture_) SDL_DestroyTexture(texture_);
        texture_ = SDL_CreateTexture(
            renderer_, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING,
            width_, height_);
        tex_w_ = width_;
        tex_h_ = height_;
        SDL_RenderSetLogicalSize(renderer_, width_, height_);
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

void VideoSystem::present() {
    if (headless_) return;

    uint16_t w = 640, h = 480;
    {
        std::lock_guard<std::mutex> lock(frame_mtx_);
        if (!front_dirty_) return;
        w = front_w_;
        h = front_h_;
        const size_t num_pixels = static_cast<size_t>(w) * h;
        argb_buf_.resize(num_pixels);
        const uint8_t* src = front_vram_.data();
        const uint32_t* pal = front_pal_.data();
        uint32_t* dst = argb_buf_.data();
        for (size_t i = 0; i < num_pixels; ++i) {
            dst[i] = pal[src[i]];
        }
        front_dirty_ = false;
    }

    // Ensure SDL window/texture matches snapshot dimensions
    if (!window_) {
        ensure_window_and_texture();
    }
    if (renderer_ && (!texture_ || tex_w_ != w || tex_h_ != h)) {
        if (texture_) SDL_DestroyTexture(texture_);
        texture_ = SDL_CreateTexture(
            renderer_, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, w, h);
        tex_w_ = w;
        tex_h_ = h;
        SDL_RenderSetLogicalSize(renderer_, w, h);
    }
    if (!texture_ || !renderer_) return;

    SDL_UpdateTexture(texture_, nullptr, argb_buf_.data(), static_cast<int>(w * 4));
    SDL_RenderClear(renderer_);
    SDL_RenderCopy(renderer_, texture_, nullptr, nullptr);
    SDL_RenderPresent(renderer_);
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
