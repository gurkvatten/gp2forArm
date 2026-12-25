#include "audio.hpp"

#include <algorithm>
#include <cstdio>

namespace gp2 {

AudioSystem::AudioSystem(uc_engine* uc, bool headless, const uint8_t* conv_ram)
    : uc_(uc),
      conv_ram_(conv_ram),
      headless_(headless),
      dma_start_time_(std::chrono::steady_clock::now()),
      last_stream_time_(std::chrono::steady_clock::now()),
      next_block_time_(std::chrono::steady_clock::now()) {
    if (!headless_) {
        if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) {
            std::fprintf(stderr, "[AUDIO] SDL_INIT_AUDIO failed: %s\n", SDL_GetError());
            headless_ = true;
        }
    }
}

uint32_t AudioSystem::live_dma_offset() const {
    const uint32_t total_dma = static_cast<uint32_t>(dma_count_) + 1u;
    if (total_dma == 0) return 0;
    return stream_offset_ % total_dma;
}

AudioSystem::~AudioSystem() {
    if (audio_dev_ != 0) {
        SDL_CloseAudioDevice(audio_dev_);
        audio_dev_ = 0;
    }
}

void AudioSystem::open_sdl_audio(int sample_rate) {
    if (headless_) return;
    sample_rate = std::clamp(sample_rate, 8000, 44100);
    if (audio_dev_ != 0 && current_rate_ == sample_rate) {
        return;
    }
    if (audio_dev_ != 0) {
        SDL_CloseAudioDevice(audio_dev_);
        audio_dev_ = 0;
    }
    SDL_AudioSpec desired{}, obtained{};
    desired.freq = sample_rate;
    desired.format = AUDIO_U8;
    desired.channels = stereo_ ? 2 : 1;
    desired.samples = 1024;
    audio_dev_ = SDL_OpenAudioDevice(nullptr, 0, &desired, &obtained, 0);
    if (audio_dev_ != 0) {
        current_rate_ = sample_rate;
        SDL_PauseAudioDevice(audio_dev_, 0);
        std::printf("[AUDIO] Opened SDL2 audio: %d Hz, %u ch, U8\n",
                    obtained.freq, obtained.channels);
    }
}

bool AudioSystem::handle_port_in(uint32_t port, uint32_t& out_val) {
    switch (port) {
        // DMA Channel 1 current address & count (advancing continuously in real time)
        case 0x0002: {
            uint32_t addr = (dma_addr_ + live_dma_offset()) & 0xFFFF;
            out_val = dma_flipflop_ ? ((addr >> 8) & 0xFF) : (addr & 0xFF);
            dma_flipflop_ = !dma_flipflop_;
            return true;
        }
        case 0x0003: {
            uint32_t off = live_dma_offset();
            uint32_t rem = (dma_count_ >= off) ? (dma_count_ - off) : 0;
            out_val = dma_flipflop_ ? ((rem >> 8) & 0xFF) : (rem & 0xFF);
            dma_flipflop_ = !dma_flipflop_;
            return true;
        }
        // Sound Blaster DSP Read Data
        case 0x022A: {
            if (!read_buf_.empty()) {
                out_val = read_buf_.front();
                read_buf_.pop_front();
            } else {
                out_val = 0xAA;
            }
            return true;
        }
        // Sound Blaster DSP Write Buffer Status (bit 7 = 0 means ready)
        case 0x022C:
            out_val = 0x00;
            return true;
        // Sound Blaster DSP Read Buffer Status & 8-bit IRQ Ack (bit 7 = 1 if data available)
        case 0x022E:
            irq_pending_ = false;
            out_val = read_buf_.empty() ? 0x00u : 0x80u;
            return true;
        // Sound Blaster Mixer Data (0x225)
        case 0x0225:
            out_val = 0x00;
            return true;
        default:
            return false;
    }
}

bool AudioSystem::handle_port_out(uint32_t port, uint32_t val) {
    const uint8_t b = static_cast<uint8_t>(val & 0xFF);
    switch (port) {
        // 8237 DMA Controller (Channel 1)
        case 0x0002:
            if (!dma_flipflop_) {
                dma_addr_ = (dma_addr_ & 0xFF00u) | b;
            } else {
                dma_addr_ = (dma_addr_ & 0x00FFu) | (static_cast<uint16_t>(b) << 8);
            }
            dma_flipflop_ = !dma_flipflop_;
            dma_cur_offset_ = 0;
            return true;
        case 0x0003:
            if (!dma_flipflop_) {
                dma_count_ = (dma_count_ & 0xFF00u) | b;
            } else {
                dma_count_ = (dma_count_ & 0x00FFu) | (static_cast<uint16_t>(b) << 8);
            }
            dma_flipflop_ = !dma_flipflop_;
            return true;
        case 0x000A: // Single channel mask
            return true;
        case 0x000B: // Mode register
            if ((b & 0x03) == 1) {
                dma_mode_ = b;
            }
            return true;
        case 0x000C: // Clear byte pointer flip-flop
            dma_flipflop_ = false;
            return true;
        case 0x0083: // DMA Channel 1 page register
            dma_page_ = b;
            return true;

        // Sound Blaster Mixer (0x224/0x225)
        case 0x0224:
            mixer_reg_ = b;
            return true;
        case 0x0225:
            if (mixer_reg_ == 0x0E) {
                stereo_ = (b & 0x02) != 0;
            }
            return true;

        // Sound Blaster DSP Reset (0x226)
        case 0x0226:
            if (b == 1) {
                reset_state_ = 1;
            } else if (b == 0 && reset_state_ == 1) {
                reset_state_ = 0;
                dma_active_ = false;
                dma_auto_init_ = false;
                pending_cmd_ = 0;
                expected_args_ = 0;
                cmd_args_.clear();
                read_buf_.clear();
                read_buf_.push_back(0xAA); // Ready!
            }
            return true;

        // Sound Blaster DSP Write Command/Data (0x22C)
        case 0x022C:
            if (expected_args_ > 0) {
                cmd_args_.push_back(b);
                if (static_cast<int>(cmd_args_.size()) >= expected_args_) {
                    uint8_t cmd = pending_cmd_;
                    pending_cmd_ = 0;
                    expected_args_ = 0;
                    process_dsp_command(cmd);
                    cmd_args_.clear();
                }
            } else {
                switch (b) {
                    case 0x40: // Set time constant (1 arg)
                        pending_cmd_ = b; expected_args_ = 1; cmd_args_.clear(); break;
                    case 0x41: // Set output sample rate (2 args)
                    case 0x42: // Set input sample rate (2 args)
                    case 0x48: // Set DMA block size (2 args)
                    case 0x14: // 8-bit single-cycle DMA (2 args: len lo, hi)
                        pending_cmd_ = b; expected_args_ = 2; cmd_args_.clear(); break;
                    case 0xC6: // SB16 8-bit auto-init DMA (3 args: mode, len lo, len hi)
                    case 0xC0: // SB16 8-bit single-cycle DMA (3 args)
                        pending_cmd_ = b; expected_args_ = 3; cmd_args_.clear(); break;
                    case 0x1C: // 8-bit auto-init DMA (uses 0x48 block size)
                    case 0x90: // High-speed 8-bit auto-init DMA
                    case 0x91: // High-speed 8-bit single-cycle DMA
                    case 0xD0: // Halt 8-bit DMA
                    case 0xD1: // Speaker on
                    case 0xD3: // Speaker off
                    case 0xD4: // Continue 8-bit DMA
                    case 0xDA: // Exit auto-init 8-bit DMA
                    case 0xE1: // Get DSP version
                    case 0xF2: // Force IRQ
                        process_dsp_command(b);
                        break;
                    default:
                        break;
                }
            }
            return true;

        default:
            return false;
    }
}

void AudioSystem::process_dsp_command(uint8_t cmd) {
    switch (cmd) {
        case 0x40: { // Set time constant
            uint8_t tc = cmd_args_[0];
            int denom = 256 - static_cast<int>(tc);
            if (denom > 0) {
                sample_rate_ = std::clamp(1000000 / denom, 8000, 44100);
            }
            break;
        }
        case 0x41:
        case 0x42: {
            int rate = (static_cast<int>(cmd_args_[0]) << 8) | cmd_args_[1];
            sample_rate_ = std::clamp(rate, 8000, 44100);
            break;
        }
        case 0x48: {
            block_size_ = (static_cast<uint32_t>(cmd_args_[0]) |
                           (static_cast<uint32_t>(cmd_args_[1]) << 8)) + 1u;
            break;
        }
        case 0x14: { // 8-bit single-cycle DMA
            block_size_ = (static_cast<uint32_t>(cmd_args_[0]) |
                           (static_cast<uint32_t>(cmd_args_[1]) << 8)) + 1u;
            dma_active_ = true;
            dma_auto_init_ = false;
            stream_offset_ = 0;
            irq_bytes_accum_ = 0;
            dma_start_time_ = last_stream_time_ = next_block_time_ = std::chrono::steady_clock::now();
            open_sdl_audio(stereo_ ? (sample_rate_ / 2) : sample_rate_);
            break;
        }
        case 0x1C:
        case 0x90: { // 8-bit auto-init DMA
            dma_active_ = true;
            dma_auto_init_ = true;
            stream_offset_ = 0;
            irq_bytes_accum_ = 0;
            dma_start_time_ = last_stream_time_ = next_block_time_ = std::chrono::steady_clock::now();
            open_sdl_audio(stereo_ ? (sample_rate_ / 2) : sample_rate_);
            break;
        }
        case 0x91: {
            dma_active_ = true;
            dma_auto_init_ = false;
            stream_offset_ = 0;
            irq_bytes_accum_ = 0;
            dma_start_time_ = last_stream_time_ = next_block_time_ = std::chrono::steady_clock::now();
            open_sdl_audio(stereo_ ? (sample_rate_ / 2) : sample_rate_);
            break;
        }
        case 0xC6:
        case 0xC0: {
            stereo_ = (cmd_args_[0] & 0x20) != 0;
            block_size_ = (static_cast<uint32_t>(cmd_args_[1]) |
                           (static_cast<uint32_t>(cmd_args_[2]) << 8)) + 1u;
            dma_active_ = true;
            dma_auto_init_ = (cmd == 0xC6);
            stream_offset_ = 0;
            irq_bytes_accum_ = 0;
            dma_start_time_ = last_stream_time_ = next_block_time_ = std::chrono::steady_clock::now();
            open_sdl_audio(sample_rate_);
            break;
        }
        case 0xD0:
            dma_active_ = false;
            break;
        case 0xD1:
            speaker_on_ = true;
            break;
        case 0xD3:
            speaker_on_ = false;
            break;
        case 0xD4:
            dma_active_ = true;
            break;
        case 0xDA:
            dma_auto_init_ = false;
            break;
        case 0xE1: // DSP version 3.02 (Sound Blaster Pro 2)
            read_buf_.push_back(0x03);
            read_buf_.push_back(0x02);
            break;
        case 0xF2: // Trigger IRQ 7 immediately
            irq_pending_ = true;
            break;
        default:
            break;
    }
}

void AudioSystem::push_audio_block() {
    // Unused; streaming now handled continuously in tick()
}

bool AudioSystem::tick() {
    if (irq_pending_) {
        irq_pending_ = false;
        return true;
    }
    if (!dma_active_) {
        return false;
    }

    const auto now = std::chrono::steady_clock::now();
    const int64_t elapsed_us =
        std::chrono::duration_cast<std::chrono::microseconds>(now - last_stream_time_).count();
    if (elapsed_us < 10000) { // Stream in ~10 ms chunks
        return false;
    }
    last_stream_time_ = now;

    const int bytes_per_sec = std::max(current_rate_ * (stereo_ ? 2 : 1), 8000);
    uint32_t to_read = static_cast<uint32_t>(
        (static_cast<int64_t>(std::min<int64_t>(elapsed_us, 50000)) * bytes_per_sec) / 1000000LL);
    if (stereo_) to_read &= ~1u;
    if (to_read == 0) return false;

    const uint32_t phys_base = (static_cast<uint32_t>(dma_page_) << 16) | dma_addr_;
    const uint32_t total_dma = std::max<uint32_t>(static_cast<uint32_t>(dma_count_) + 1u, 1u);

    pcm_buf_.resize(to_read);
    uint32_t pos = 0;
    while (pos < to_read) {
        uint32_t chunk = std::min(to_read - pos, total_dma - stream_offset_);
        const uint32_t addr = phys_base + stream_offset_;
        if (conv_ram_ && addr + chunk <= 0x00100000u) {
            std::memcpy(pcm_buf_.data() + pos, conv_ram_ + addr, chunk);
        } else {
            uc_mem_read(uc_, addr, pcm_buf_.data() + pos, chunk);
        }
        stream_offset_ = (stream_offset_ + chunk) % total_dma;
        pos += chunk;
    }

    if (!headless_ && audio_dev_ != 0 && speaker_on_) {
        const uint32_t max_queue = static_cast<uint32_t>(bytes_per_sec / 3);
        if (SDL_GetQueuedAudioSize(audio_dev_) < max_queue) {
            SDL_QueueAudio(audio_dev_, pcm_buf_.data(), static_cast<Uint32>(pcm_buf_.size()));
        }
    }

    dma_cur_offset_ = stream_offset_;
    irq_bytes_accum_ += to_read;
    if (block_size_ > 0 && irq_bytes_accum_ >= block_size_) {
        irq_bytes_accum_ %= block_size_;
        if (!dma_auto_init_) {
            dma_active_ = false;
        }
        return true; // Fire IRQ 7 so HMI refills the DMA buffer
    }
    return false;
}

} // namespace gp2
