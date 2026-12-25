#pragma once

#include <chrono>
#include <cstdint>
#include <deque>
#include <vector>
#include <SDL.h>
#include <unicorn/unicorn.h>

namespace gp2 {

// Emulates Sound Blaster DSP (ports 0x220-0x22F) + 8-bit DMA Channel 1 + SDL2 Audio output.
class AudioSystem {
public:
    explicit AudioSystem(uc_engine* uc, bool headless = false, const uint8_t* conv_ram = nullptr);
    ~AudioSystem();

    AudioSystem(const AudioSystem&) = delete;
    AudioSystem& operator=(const AudioSystem&) = delete;

    // Port I/O handlers (returns true if port belongs to SB or DMA1)
    bool handle_port_in(uint32_t port, uint32_t& out_val);
    bool handle_port_out(uint32_t port, uint32_t val);

    // Called periodically from the VM loop; returns true when IRQ 7 (INT 0x0F) should fire.
    bool tick();

private:
    void open_sdl_audio(int sample_rate);
    void process_dsp_command(uint8_t cmd);
    void push_audio_block();

    uc_engine* uc_ = nullptr;
    const uint8_t* conv_ram_ = nullptr;
    bool headless_ = false;
    std::vector<uint8_t> pcm_buf_;

    // SDL2 audio device
    SDL_AudioDeviceID audio_dev_ = 0;
    int current_rate_ = 22050;
    bool stereo_ = false;

    // DMA Channel 1 state
    bool dma_flipflop_ = false;
    uint16_t dma_addr_ = 0;
    uint16_t dma_count_ = 0;
    uint8_t dma_page_ = 0;
    uint8_t dma_mode_ = 0;
    uint32_t dma_cur_offset_ = 0;
    uint32_t stream_offset_ = 0;
    uint32_t irq_bytes_accum_ = 0;
    std::chrono::steady_clock::time_point dma_start_time_;
    std::chrono::steady_clock::time_point last_stream_time_;

    uint32_t live_dma_offset() const;

    // Sound Blaster DSP state
    uint8_t reset_state_ = 0;
    uint8_t mixer_reg_ = 0;
    std::deque<uint8_t> read_buf_;
    uint8_t pending_cmd_ = 0;
    int expected_args_ = 0;
    std::vector<uint8_t> cmd_args_;

    int sample_rate_ = 22050;
    uint32_t block_size_ = 1024;
    bool dma_active_ = false;
    bool dma_auto_init_ = false;
    bool speaker_on_ = true;
    bool irq_pending_ = false;

    std::chrono::steady_clock::time_point next_block_time_;
};

} // namespace gp2
