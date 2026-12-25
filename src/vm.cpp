#include "vm.hpp"
#include "hle_common.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace gp2 {

namespace {

void check_uc(uc_err err, const char* what) {
    if (err != UC_ERR_OK) {
        throw std::runtime_error(std::string(what) + ": " + uc_strerror(err));
    }
}

} // namespace

Gp2Vm::Gp2Vm(VmConfig config) : config_(std::move(config)) {
    check_uc(uc_open(UC_ARCH_X86, UC_MODE_32, &uc_), "uc_open");
}

Gp2Vm::~Gp2Vm() {
    dos_.reset();
    dpmi_.reset();
    audio_.reset();
    input_.reset();
    video_.reset();
    if (uc_) {
        uc_close(uc_);
        uc_ = nullptr;
    }
}

void Gp2Vm::setup_psp_and_env() {
    uint8_t psp[256]{};
    psp[0x00] = 0xCD; // INT 20h
    psp[0x01] = 0x20;
    psp[0x2C] = static_cast<uint8_t>(kSelEnv & 0xFF);
    psp[0x2D] = static_cast<uint8_t>((kSelEnv >> 8) & 0xFF);
    psp[0x80] = 0x00;
    psp[0x81] = '\r';
    check_uc(uc_mem_write(uc_, kPspAddr, psp, sizeof(psp)), "uc_mem_write(PSP)");

    std::vector<uint8_t> env;
    auto push_str = [&](const char* s) {
        env.insert(env.end(), s, s + std::strlen(s) + 1);
    };
    push_str("PATH=C:\\GP2");
    push_str("COMSPEC=C:\\COMMAND.COM");
    env.push_back(0);
    env.push_back(1);
    env.push_back(0);
    push_str("C:\\GP2\\GP2.EXE");
    check_uc(uc_mem_write(uc_, kEnvAddr, env.data(), env.size()), "uc_mem_write(ENV)");
}

void Gp2Vm::setup_memory_and_gdt(const LeImage& image) {
    check_uc(uc_mem_map(uc_, kConvMemBase, kConvMemSize, UC_PROT_ALL), "map conv mem");
    check_uc(uc_mem_map(uc_, kGdtAddr, 0x00100000, UC_PROT_ALL), "map sys/GDT mem");
    check_uc(uc_mem_map(uc_, kExtMemBase, kExtMemSize, UC_PROT_ALL), "map ext mem");
    check_uc(uc_mem_map(uc_, kLfbBase, kLfbSize, UC_PROT_ALL), "map VESA LFB");

    VideoConfig vcfg;
    vcfg.headless = config_.headless;
    vcfg.window_width = config_.window_width;
    vcfg.window_height = config_.window_height;
    vcfg.fullscreen = config_.fullscreen;
    vcfg.linear_filter = config_.linear_filter;
    vcfg.aspect_mode = config_.aspect_mode;
    vcfg.frame_blend = config_.frame_blend;
    video_ = std::make_unique<VideoSystem>(uc_, vcfg);
    input_ = std::make_unique<InputSystem>();
    audio_ = std::make_unique<AudioSystem>(uc_, config_.headless || !config_.audio_enabled);
    dpmi_ = std::make_unique<DpmiHle>(uc_, kGdtAddr, kConvHeapBase, kConvHeapEnd,
                                      kExtHeapBase, kExtHeapEnd);
    dos_ = std::make_unique<DosHle>(uc_, *dpmi_, *video_, *input_, config_.game_dir, kSelPsp);
    dpmi_->set_real_mode_int_handler([this](uint8_t intno, DpmiRmcs& rmcs) {
        return dos_->handle_rm_int(intno, rmcs);
    });

    uint32_t obj2_base = 0;
    for (const auto& obj : image.objects) {
        if (obj.is_executable() && !obj.is_32bit()) {
            obj2_base = obj.load_base;
            break;
        }
    }

    dpmi_->register_gdt_entry(0, 0, 0, 0, 0);                            // 0x00: Null
    dpmi_->register_gdt_entry(1, 0x00000000, 0xFFFFFFFF, 0x9A, 0xC);     // 0x08: 32-bit flat code
    dpmi_->register_gdt_entry(2, 0x00000000, 0xFFFFFFFF, 0x92, 0xC);     // 0x10: 32-bit flat data
    dpmi_->register_gdt_entry(3, obj2_base, 0x0000FFFF, 0x9A, 0x0);      // 0x18: 16-bit code (Obj 2)
    dpmi_->register_gdt_entry(4, kPspAddr, 0x000000FF, 0x92, 0x4);       // 0x20: PSP data
    dpmi_->register_gdt_entry(5, kEnvAddr, 0x00000FFF, 0x92, 0x4);       // 0x28: ENV data

    uc_x86_mmr gdtr{};
    gdtr.base = kGdtAddr;
    gdtr.limit = kGdtSize - 1;
    check_uc(uc_reg_write(uc_, UC_X86_REG_GDTR, &gdtr), "write GDTR");

    uint32_t cs = kSelCode32;
    uint32_t ds = kSelData32;
    uint32_t es = kSelData32;
    uint32_t ss = kSelData32;
    uint32_t fs = 0;
    uint32_t gs = 0;
    check_uc(uc_reg_write(uc_, UC_X86_REG_CS, &cs), "write CS");
    check_uc(uc_reg_write(uc_, UC_X86_REG_DS, &ds), "write DS");
    check_uc(uc_reg_write(uc_, UC_X86_REG_ES, &es), "write ES");
    check_uc(uc_reg_write(uc_, UC_X86_REG_SS, &ss), "write SS");
    check_uc(uc_reg_write(uc_, UC_X86_REG_FS, &fs), "write FS");
    check_uc(uc_reg_write(uc_, UC_X86_REG_GS, &gs), "write GS");

    setup_psp_and_env();

    // Populate minimal BIOS Data Area (BDA) at 0x0400
    mem_write16(uc_, 0x0410, 0x0023); // Equipment list (VGA + FPU + floppy)
    mem_write16(uc_, 0x0413, 640);    // 640 KB conventional memory
    mem_write8(uc_, 0x0449, 0x03);    // Video mode 3
    mem_write16(uc_, 0x044A, 80);     // 80 columns
    mem_write16(uc_, 0x0463, 0x03D4); // VGA CRTC base port

    // Default protected-mode IRETD stubs so chained ISRs return cleanly
    const uint8_t iretd_op = 0xCF;
    uc_mem_write(uc_, kIretStubAddr, &iretd_op, 1);
    // Default INT 08h stub: inc dword ptr [0x0000046C]; iretd
    const uint8_t int08_stub[] = {0xFF, 0x05, 0x6C, 0x04, 0x00, 0x00, 0xCF};
    uc_mem_write(uc_, kInt08StubAddr, int08_stub, sizeof(int08_stub));
    for (int i = 0; i < 256; ++i) {
        dpmi_->set_pm_vector(static_cast<uint8_t>(i), kSelCode32,
                             (i == 0x08) ? kInt08StubAddr : kIretStubAddr);
    }
}

void Gp2Vm::load_image(const LeImage& image) {
    setup_memory_and_gdt(image);

    for (const auto& obj : image.objects) {
        if (obj.load_base < kExtMemBase ||
            obj.load_base + obj.data.size() > kExtMemBase + kExtMemSize) {
            throw std::runtime_error("LE object does not fit in mapped extended memory");
        }
        check_uc(uc_mem_write(uc_, obj.load_base, obj.data.data(), obj.data.size()),
                 "uc_mem_write(LE object)");
    }

    entry_eip_ = image.entry_eip();
    initial_esp_ = image.initial_esp();

    check_uc(uc_reg_write(uc_, UC_X86_REG_EIP, &entry_eip_), "write EIP");
    check_uc(uc_reg_write(uc_, UC_X86_REG_ESP, &initial_esp_), "write ESP");

    uc_hook h_intr = 0, h_in = 0, h_out = 0, h_unmapped = 0;
    check_uc(uc_hook_add(uc_, &h_intr, UC_HOOK_INTR,
                         reinterpret_cast<void*>(on_interrupt), this, 1, 0),
             "hook INTR");
    check_uc(uc_hook_add(uc_, &h_in, UC_HOOK_INSN,
                         reinterpret_cast<void*>(on_port_in), this, 1, 0, UC_X86_INS_IN),
             "hook IN");
    check_uc(uc_hook_add(uc_, &h_out, UC_HOOK_INSN,
                         reinterpret_cast<void*>(on_port_out), this, 1, 0, UC_X86_INS_OUT),
             "hook OUT");
    check_uc(uc_hook_add(uc_, &h_unmapped, UC_HOOK_MEM_UNMAPPED,
                         reinterpret_cast<void*>(on_unmapped_mem), this, 1, 0),
             "hook UNMAPPED");
}

void Gp2Vm::inject_irq(uint8_t intno) {
    const uint32_t eflags = reg_read32(uc_, UC_X86_REG_EFLAGS);
    if ((eflags & 0x200u) == 0) {
        return; // Interrupts disabled (CLI)
    }
    const PmVector vec = dpmi_->get_pm_vector(intno);
    if (intno == 0x08 && (vec.offset == 0 || vec.offset == kInt08StubAddr)) {
        mem_write32(uc_, 0x046C, mem_read32(uc_, 0x046C) + 1);
        return;
    }
    if (vec.offset == 0 || vec.offset == kIretStubAddr) {
        return;
    }

    const uint32_t eip = reg_read32(uc_, UC_X86_REG_EIP);
    const uint32_t cs = reg_read32(uc_, UC_X86_REG_CS);
    uint32_t esp = reg_read32(uc_, UC_X86_REG_ESP);

    esp -= 4; mem_write32(uc_, esp, eflags);
    esp -= 4; mem_write32(uc_, esp, cs);
    esp -= 4; mem_write32(uc_, esp, eip);

    reg_write32(uc_, UC_X86_REG_ESP, esp);
    reg_write32(uc_, UC_X86_REG_EFLAGS, eflags & ~0x200u); // Clear IF
    reg_write32(uc_, UC_X86_REG_CS, vec.selector);
    reg_write32(uc_, UC_X86_REG_EIP, vec.offset);
}

void Gp2Vm::dispatch_mouse_callback(const MouseEvent& ev) {
    const MouseCallback cb = input_->mouse_callback();
    if (cb.offset == 0 || (ev.condition_mask & cb.mask) == 0) {
        return;
    }

    // Save full CPU register state around far call into GP2's INT 33h callback
    const uint32_t saved_eax = reg_read32(uc_, UC_X86_REG_EAX);
    const uint32_t saved_ebx = reg_read32(uc_, UC_X86_REG_EBX);
    const uint32_t saved_ecx = reg_read32(uc_, UC_X86_REG_ECX);
    const uint32_t saved_edx = reg_read32(uc_, UC_X86_REG_EDX);
    const uint32_t saved_esi = reg_read32(uc_, UC_X86_REG_ESI);
    const uint32_t saved_edi = reg_read32(uc_, UC_X86_REG_EDI);
    const uint32_t saved_ebp = reg_read32(uc_, UC_X86_REG_EBP);
    const uint32_t saved_esp = reg_read32(uc_, UC_X86_REG_ESP);
    const uint32_t saved_eip = reg_read32(uc_, UC_X86_REG_EIP);
    const uint32_t saved_eflags = reg_read32(uc_, UC_X86_REG_EFLAGS);
    const uint32_t saved_cs = reg_read32(uc_, UC_X86_REG_CS);
    const uint32_t saved_ds = reg_read32(uc_, UC_X86_REG_DS);
    const uint32_t saved_es = reg_read32(uc_, UC_X86_REG_ES);

    // Push 32-bit far return frame (CS:EIP -> kMouseRetAddr) for RETF
    uint32_t esp = saved_esp;
    esp -= 4; mem_write32(uc_, esp, kSelCode32);
    esp -= 4; mem_write32(uc_, esp, kMouseRetAddr);

    reg_write32(uc_, UC_X86_REG_ESP, esp);
    reg_write32(uc_, UC_X86_REG_CS, cb.selector);
    reg_write32(uc_, UC_X86_REG_EAX, ev.condition_mask);
    reg_write32(uc_, UC_X86_REG_EBX, ev.buttons);
    reg_write32(uc_, UC_X86_REG_ECX, static_cast<uint16_t>(ev.x));
    reg_write32(uc_, UC_X86_REG_EDX, static_cast<uint16_t>(ev.y));
    reg_write32(uc_, UC_X86_REG_ESI, static_cast<uint16_t>(ev.total_mickey_x));
    reg_write32(uc_, UC_X86_REG_EDI, static_cast<uint16_t>(ev.total_mickey_y));

    uc_emu_start(uc_, cb.offset, kMouseRetAddr, 0, 20000);

    reg_write32(uc_, UC_X86_REG_EAX, saved_eax);
    reg_write32(uc_, UC_X86_REG_EBX, saved_ebx);
    reg_write32(uc_, UC_X86_REG_ECX, saved_ecx);
    reg_write32(uc_, UC_X86_REG_EDX, saved_edx);
    reg_write32(uc_, UC_X86_REG_ESI, saved_esi);
    reg_write32(uc_, UC_X86_REG_EDI, saved_edi);
    reg_write32(uc_, UC_X86_REG_EBP, saved_ebp);
    reg_write32(uc_, UC_X86_REG_ESP, saved_esp);
    reg_write32(uc_, UC_X86_REG_EIP, saved_eip);
    reg_write32(uc_, UC_X86_REG_EFLAGS, saved_eflags);
    reg_write32(uc_, UC_X86_REG_CS, saved_cs);
    reg_write32(uc_, UC_X86_REG_DS, saved_ds);
    reg_write32(uc_, UC_X86_REG_ES, saved_es);
}

void Gp2Vm::run() {
    std::printf("[VM] Starting execution at EIP=0x%08x ESP=0x%08x (%s)\n",
                entry_eip_, initial_esp_,
                config_.headless ? "headless" : "SDL2 interactive");

    constexpr uint64_t kSliceInsns = 250000;
    uint64_t executed = 0;
    uc_err err = UC_ERR_OK;

    using clock = std::chrono::steady_clock;
    std::atomic<bool> running{true};
    stopped_unhandled_ = false;

    auto cpu_loop = [&]() {
        auto last_publish = clock::now();
        auto last_timer = clock::now();
        auto next_mouse_btn_time = clock::now();

        while (running.load(std::memory_order_relaxed) &&
               !stopped_unhandled_ && !(dos_ && dos_->exited())) {
            if (config_.max_instructions > 0 && executed >= config_.max_instructions) {
                break;
            }
            const uint32_t eip = reg_read32(uc_, UC_X86_REG_EIP);
            uint64_t batch = kSliceInsns;
            if (config_.max_instructions > 0) {
                batch = std::min(batch, config_.max_instructions - executed);
            }
            err = uc_emu_start(uc_, eip, 0, 0, batch);
            executed += batch;
            if (err != UC_ERR_OK || stopped_unhandled_ || (dos_ && dos_->exited())) {
                break;
            }

            // Deliver queued keyboard scancodes to GP2's real-mode INT 15h AH=4Fh bitmask
            if (input_->has_scancode()) {
                const RmVector rm15 = dpmi_->get_rm_vector(0x15);
                if (rm15.segment != 0) {
                    const uint32_t kbd_base = static_cast<uint32_t>(rm15.segment) << 4;
                    while (input_->has_scancode()) {
                        const uint8_t code = input_->pop_scancode();
                        const bool released = (code & 0x80u) != 0;
                        const uint8_t sc = code & 0x7Fu;
                        const uint32_t byte_addr = kbd_base + (sc >> 3);
                        uint8_t mask = mem_read8(uc_, byte_addr);
                        if (released) {
                            mask &= static_cast<uint8_t>(~(1u << (sc & 7u)));
                        } else {
                            mask |= static_cast<uint8_t>(1u << (sc & 7u));
                            if (mem_read8(uc_, kbd_base + 0x11) == 0xFF) {
                                mem_write8(uc_, kbd_base + 0x12, 0xFF);
                                mem_write8(uc_, kbd_base + 0x14, sc);
                            }
                        }
                        mem_write8(uc_, byte_addr, mask);
                    }
                } else {
                    inject_irq(0x09);
                }
            }

            if (config_.headless) {
                if (audio_ && audio_->tick()) {
                    inject_irq(0x0F);
                }
                inject_irq(0x08);
            } else {
                const auto now = clock::now();

                // Stream audio & fire Sound Blaster IRQ 7 (INT 0x0F)
                if (audio_ && audio_->tick()) {
                    inject_irq(0x0F);
                }

                // Dispatch mouse callbacks with >= 50 ms button spacing
                if (input_->has_mouse_event() && now >= next_mouse_btn_time) {
                    MouseEvent ev = input_->pop_mouse_event();
                    dispatch_mouse_callback(ev);
                    if ((ev.condition_mask & 0x007Eu) != 0) {
                        next_mouse_btn_time = now + std::chrono::milliseconds(50);
                    }
                }

                // Fire PIT Channel 0 timer IRQ at exact programmed frequency
                const uint32_t div = (pit_divisor_ == 0) ? 65536u : static_cast<uint32_t>(pit_divisor_);
                const auto pit_period = std::chrono::microseconds(
                    std::clamp<int64_t>((static_cast<int64_t>(div) * 1000000LL) / 1193182LL,
                                        5000, 55000));
                if (now - last_timer >= pit_period) {
                    last_timer += pit_period;
                    if (now - last_timer > std::chrono::milliseconds(100)) {
                        last_timer = now;
                    }
                    inject_irq(0x08);
                }

                // Publish thread-safe framebuffer snapshot at ~60 Hz
                if (now - last_publish >= std::chrono::milliseconds(16)) {
                    last_publish = now;
                    video_->publish_frame();
                }
            }
        }
        running.store(false, std::memory_order_relaxed);
    };

    if (config_.headless) {
        cpu_loop();
    } else {
        // Run x86-32 CPU + Audio + PIT on a dedicated thread so macOS Metal presentation
        // and Cocoa event polling on the main thread NEVER stall emulation or audio!
        std::thread cpu_thread(cpu_loop);
        while (running.load(std::memory_order_relaxed)) {
            HostActions act = input_->poll_sdl_events(video_->width(), video_->height());
            if (act.quit) {
                running.store(false, std::memory_order_relaxed);
                break;
            }
            if (act.toggle_fullscreen) video_->toggle_fullscreen();
            if (act.cycle_aspect) video_->cycle_aspect_mode();
            if (act.toggle_frame_blend) video_->toggle_frame_blend();
            video_->present();
            std::this_thread::sleep_for(std::chrono::milliseconds(4));
        }
        cpu_thread.join();
    }

    if (!config_.dump_frame_path.empty()) {
        if (video_->save_ppm(config_.dump_frame_path.c_str())) {
            std::printf("[VIDEO] Saved framebuffer snapshot to %s (%ux%u)\n",
                        config_.dump_frame_path.c_str(), video_->width(), video_->height());
        }
    }

    if (err != UC_ERR_OK) {
        std::printf("[VM] Execution stopped with error: %s\n", uc_strerror(err));
    } else if (dos_ && dos_->exited()) {
        std::printf("[VM] Program exited normally (code %u, interrupts handled: %llu)\n",
                    dos_->exit_code(), static_cast<unsigned long long>(interrupt_count_));
    } else {
        std::printf("[VM] Execution ended (insns=%llu, interrupts=%llu)\n",
                    static_cast<unsigned long long>(executed),
                    static_cast<unsigned long long>(interrupt_count_));
    }
    dump_registers();
}

void Gp2Vm::dump_registers() const {
    uint32_t eax = reg_read32(uc_, UC_X86_REG_EAX);
    uint32_t ebx = reg_read32(uc_, UC_X86_REG_EBX);
    uint32_t ecx = reg_read32(uc_, UC_X86_REG_ECX);
    uint32_t edx = reg_read32(uc_, UC_X86_REG_EDX);
    uint32_t esi = reg_read32(uc_, UC_X86_REG_ESI);
    uint32_t edi = reg_read32(uc_, UC_X86_REG_EDI);
    uint32_t ebp = reg_read32(uc_, UC_X86_REG_EBP);
    uint32_t esp = reg_read32(uc_, UC_X86_REG_ESP);
    uint32_t eip = reg_read32(uc_, UC_X86_REG_EIP);
    uint32_t eflags = reg_read32(uc_, UC_X86_REG_EFLAGS);

    std::printf("  EIP=%08x  ESP=%08x  EBP=%08x  EFLAGS=%08x\n", eip, esp, ebp, eflags);
    std::printf("  EAX=%08x  EBX=%08x  ECX=%08x  EDX=%08x\n", eax, ebx, ecx, edx);
    std::printf("  ESI=%08x  EDI=%08x\n", esi, edi);
}

void Gp2Vm::on_interrupt(uc_engine* uc, uint32_t intno, void* user_data) {
    auto* vm = static_cast<Gp2Vm*>(user_data);
    vm->interrupt_count_++;

    bool handled = false;
    switch (intno) {
        case 0x10: handled = vm->dos_->handle_int10(); break;
        case 0x11: set_ax(uc, 0x0023); handled = true; break;
        case 0x12: set_ax(uc, 640); handled = true; break;
        case 0x16: handled = vm->dos_->handle_int16(); break;
        case 0x1A: handled = vm->dos_->handle_int1a(); break;
        case 0x21: handled = vm->dos_->handle_int21(); break;
        case 0x2F: handled = vm->dos_->handle_int2f(); break;
        case 0x31: handled = vm->dpmi_->handle_int31(); break;
        case 0x33: handled = vm->dos_->handle_int33(); break;
        default: break;
    }

    if (!handled) {
        uint32_t eip = reg_read32(uc, UC_X86_REG_EIP);
        uint32_t eax = reg_read32(uc, UC_X86_REG_EAX);
        uint32_t ebx = reg_read32(uc, UC_X86_REG_EBX);
        uint32_t ecx = reg_read32(uc, UC_X86_REG_ECX);
        uint32_t edx = reg_read32(uc, UC_X86_REG_EDX);
        std::printf("[UNHANDLED INT 0x%02x] EIP=0x%08x EAX=0x%08x EBX=0x%08x ECX=0x%08x EDX=0x%08x\n",
                    intno, eip, eax, ebx, ecx, edx);
        vm->stopped_unhandled_ = true;
        uc_emu_stop(uc);
    }
}

uint32_t Gp2Vm::on_port_in(uc_engine* uc, uint32_t port, int size, void* user_data) {
    auto* vm = static_cast<Gp2Vm*>(user_data);
    uint32_t sb_val = 0;
    if (vm->audio_ && vm->audio_->handle_port_in(port, sb_val)) {
        return sb_val;
    }
    switch (port) {
        case 0x0040: { // PIT Channel 0 counter read
            uint32_t val = vm->pit_read_hi_ ? ((vm->pit_latch_ >> 8) & 0xFF) : (vm->pit_latch_ & 0xFF);
            vm->pit_read_hi_ = !vm->pit_read_hi_;
            return val;
        }
        case 0x0060: // Keyboard controller data port
            return vm->input_->pop_scancode();
        case 0x0064: // Keyboard controller status port (bit 0 = output buffer full)
            return vm->input_->has_scancode() ? 0x01u : 0x00u;
        case 0x0201: // PC Gameport / Joystick (mapped from SDL2 GameController)
            return vm->input_->gameport_read();
        case 0x03C9: // VGA DAC data read
            return vm->video_->dac_read_data();
        case 0x03DA: // VGA Input Status Register 1 (retrace + display enable)
            vm->vga_retrace_toggle_ ^= 0x09;
            return vm->vga_retrace_toggle_;
        default:
            break;
    }
    if (vm->config_.trace_io) {
        uint32_t eip = reg_read32(uc, UC_X86_REG_EIP);
        std::printf("[IO IN ] EIP=0x%08x  port=0x%04x size=%d\n", eip, port, size);
    }
    return 0;
}

void Gp2Vm::on_port_out(uc_engine* uc, uint32_t port, int size, uint32_t value, void* user_data) {
    auto* vm = static_cast<Gp2Vm*>(user_data);
    if (vm->audio_ && vm->audio_->handle_port_out(port, value)) {
        return;
    }
    switch (port) {
        case 0x0040: { // PIT Channel 0 reload divisor (lo then hi)
            const uint8_t b = static_cast<uint8_t>(value & 0xFF);
            if (!vm->pit_expect_hi_) {
                vm->pit_write_lo_ = b;
                vm->pit_expect_hi_ = true;
            } else {
                vm->pit_divisor_ = static_cast<uint16_t>(vm->pit_write_lo_) |
                                   (static_cast<uint16_t>(b) << 8);
                vm->pit_expect_hi_ = false;
            }
            return;
        }
        case 0x0043: { // PIT Mode/Command register
            const uint8_t cmd = static_cast<uint8_t>(value & 0xFF);
            if ((cmd & 0xC0) == 0x00) { // Channel 0
                if ((cmd & 0x30) == 0x00) {
                    // Latch current counter value derived from monotonic clock
                    auto us = std::chrono::duration_cast<std::chrono::microseconds>(
                                  std::chrono::steady_clock::now().time_since_epoch())
                                  .count();
                    uint32_t div = (vm->pit_divisor_ == 0) ? 65536u : vm->pit_divisor_;
                    uint32_t ticks = static_cast<uint32_t>((us * 1193182LL / 1000000LL) % div);
                    vm->pit_latch_ = static_cast<uint16_t>((div - ticks) & 0xFFFF);
                    vm->pit_read_hi_ = false;
                } else {
                    vm->pit_expect_hi_ = false;
                }
            }
            return;
        }
        case 0x0201: // PC Gameport trigger
            vm->input_->gameport_trigger();
            return;
        case 0x03C7: // VGA DAC read index
            vm->video_->dac_set_read_index(static_cast<uint8_t>(value & 0xFF));
            return;
        case 0x03C8: // VGA DAC write index
            vm->video_->dac_set_write_index(static_cast<uint8_t>(value & 0xFF));
            return;
        case 0x03C9: // VGA DAC data write
            vm->video_->dac_write_data(static_cast<uint8_t>(value & 0xFF));
            return;
        default:
            break;
    }
    if (vm->config_.trace_io) {
        uint32_t eip = reg_read32(uc, UC_X86_REG_EIP);
        std::printf("[IO OUT] EIP=0x%08x  port=0x%04x size=%d val=0x%x\n", eip, port, size, value);
    }
}

bool Gp2Vm::on_unmapped_mem(uc_engine* uc, uc_mem_type type, uint64_t address,
                            int size, int64_t value, void* user_data) {
    (void)user_data;
    uint32_t eip = reg_read32(uc, UC_X86_REG_EIP);
    std::printf("[MEM UNMAPPED] type=%d EIP=0x%08x addr=0x%08llx size=%d val=0x%llx\n",
                static_cast<int>(type), eip,
                static_cast<unsigned long long>(address), size,
                static_cast<unsigned long long>(value));
    return false;
}

} // namespace gp2
