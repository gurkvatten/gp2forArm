#pragma once

#include "audio.hpp"
#include "dos_hle.hpp"
#include "dpmi_hle.hpp"
#include "input.hpp"
#include "le_loader.hpp"
#include "video.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <unicorn/unicorn.h>

namespace gp2 {

struct VmConfig {
    std::filesystem::path game_dir;
    std::filesystem::path mod_dir;
    uint64_t max_instructions = 0; // 0 = run interactively until quit/exit
    bool headless = false;
    bool trace_io = false;
    int window_width = 1280;
    int window_height = 720;
    bool fullscreen = false;
    bool linear_filter = true;
    AspectMode aspect_mode = AspectMode::Native4x3;
    bool frame_blend = false;
    bool animated_cockpit = true;
    UpscalerMode upscaler = UpscalerMode::Sharp;
    ControlProfile controls = ControlProfile::Classic;
    float steering_deadzone = 0.08f;
    float steering_sensitivity = 1.0f;
    bool audio_enabled = true;
    std::string dump_frame_path;   // Optional: save final frame as PPM
};

class Gp2Vm {
public:
    explicit Gp2Vm(VmConfig config);
    ~Gp2Vm();

    Gp2Vm(const Gp2Vm&) = delete;
    Gp2Vm& operator=(const Gp2Vm&) = delete;

    void load_image(const LeImage& image);
    void run();
    void dump_registers() const;

private:
    void setup_memory_and_gdt(const LeImage& image);
    void setup_psp_and_env();
    void inject_irq(uint8_t intno);
    void dispatch_mouse_callback(const MouseEvent& ev);
    void apply_hor_plus_fov(AspectMode mode);
    void apply_cockpit_3d_wheels(bool enable);

    static void on_interrupt(uc_engine* uc, uint32_t intno, void* user_data);
    static uint32_t on_port_in(uc_engine* uc, uint32_t port, int size, void* user_data);
    static void on_port_out(uc_engine* uc, uint32_t port, int size, uint32_t value, void* user_data);
    static void on_code_yield(uc_engine* uc, uint64_t address, uint32_t size, void* user_data);
    static bool on_unmapped_mem(uc_engine* uc, uc_mem_type type, uint64_t address,
                                int size, int64_t value, void* user_data);

    static constexpr uint32_t kConvMemBase   = 0x00000000;
    static constexpr uint32_t kConvMemSize   = 0x00100000; // 1 MB
    static constexpr uint32_t kPspAddr       = 0x00010000;
    static constexpr uint32_t kEnvAddr       = 0x00011000;
    static constexpr uint32_t kConvHeapBase  = 0x00020000;
    static constexpr uint32_t kConvHeapEnd   = 0x0009E000;

    static constexpr uint32_t kGdtAddr       = 0x00100000;
    static constexpr uint32_t kGdtSize       = 0x00010000; // 64 KB
    static constexpr uint32_t kIretStubAddr  = 0x00110000;
    static constexpr uint32_t kInt08StubAddr = 0x00110010;
    static constexpr uint32_t kMouseRetAddr  = 0x00110020;
    static constexpr uint32_t kExtMemBase    = 0x00200000;
    static constexpr uint32_t kExtMemSize    = 0x02000000; // 32 MB
    static constexpr uint32_t kExtHeapBase   = 0x00800000; // Above LE objects
    static constexpr uint32_t kExtHeapEnd    = kExtMemBase + kExtMemSize;

    static constexpr uint32_t kLfbBase       = 0xE0000000;
    static constexpr uint32_t kLfbSize       = 0x00400000; // 4 MB VESA LFB

    static constexpr uint16_t kSelCode32     = 0x0008;
    static constexpr uint16_t kSelData32     = 0x0010;
    static constexpr uint16_t kSelCode16     = 0x0018;
    static constexpr uint16_t kSelPsp        = 0x0020;
    static constexpr uint16_t kSelEnv        = 0x0028;

    VmConfig config_;
    uc_engine* uc_ = nullptr;
    uint8_t* conv_ram_ = nullptr; // Page-aligned 1 MB host backing for 0x00000000..0x000FFFFF
    uint8_t* ext_ram_ = nullptr;  // Page-aligned 32 MB host backing for 0x00200000..0x021FFFFF
    std::unique_ptr<VideoSystem> video_;
    std::unique_ptr<InputSystem> input_;
    std::unique_ptr<AudioSystem> audio_;
    std::unique_ptr<DpmiHle> dpmi_;
    std::unique_ptr<DosHle> dos_;

    uint32_t entry_eip_ = 0;
    uint32_t initial_esp_ = 0;
    uint64_t interrupt_count_ = 0;
    uint32_t vga_retrace_toggle_ = 0;
    bool stopped_unhandled_ = false;

    // 8253/8254 PIT Channel 0 & Channel 2 timer state
    uint16_t pit_divisor_ = 65535; // Default ~18.2 Hz
    uint8_t pit_write_lo_ = 0;
    bool pit_expect_hi_ = false;
    uint16_t pit_latch_ = 0;
    bool pit_read_hi_ = false;

    uint16_t pit2_reload_ = 18642;
    uint8_t pit2_write_lo_ = 0;
    bool pit2_expect_hi_ = false;
    uint16_t pit2_latch_ = 0;
    bool pit2_read_hi_ = false;
    uint8_t port61_val_ = 0;
    std::chrono::steady_clock::time_point pit2_start_time_{};

    // GP2 v1.0b Hor+ 3D Widescreen & 3D Cockpit Wheels hook state
    uint32_t obj1_base_ = 0;
    uint32_t obj3_base_ = 0;
    bool hor_plus_verified_ = false;
    bool cockpit_3d_verified_ = false;
    std::atomic<int> pending_aspect_mode_{-1};
    std::atomic<int> pending_cockpit_3d_{-1};

    // Same-thread synchronous yield for full-speed count=0 TCG block chaining
    bool fast_mode_ = false;
    bool fast_mode_paused_ = false;
    uint32_t resume_yield_hits_ = 0;
    std::chrono::steady_clock::time_point fast_mode_resume_after_{};
    uint32_t yield_check_ = 0;
    std::chrono::steady_clock::time_point next_yield_time_{};
};

} // namespace gp2
