#include "vm.hpp"
#include "hle_common.hpp"

#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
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

    dpmi_ = std::make_unique<DpmiHle>(uc_, kGdtAddr, kConvHeapBase, kConvHeapEnd,
                                      kExtHeapBase, kExtHeapEnd);
    dos_ = std::make_unique<DosHle>(uc_, *dpmi_, config_.game_dir, kSelPsp);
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

void Gp2Vm::inject_timer_irq() {
    const uint32_t eflags = reg_read32(uc_, UC_X86_REG_EFLAGS);
    if ((eflags & 0x200u) == 0) {
        return; // Interrupts disabled (CLI)
    }
    const PmVector vec = dpmi_->get_pm_vector(0x08);
    if (vec.offset == 0 || vec.offset == kInt08StubAddr) {
        // Just bump BDA tick counter directly
        mem_write32(uc_, 0x046C, mem_read32(uc_, 0x046C) + 1);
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

void Gp2Vm::run() {
    std::printf("[VM] Starting execution at EIP=0x%08x ESP=0x%08x (max %llu insns)\n",
                entry_eip_, initial_esp_, static_cast<unsigned long long>(config_.max_instructions));

    constexpr uint64_t kSliceInsns = 250000;
    uint64_t executed = 0;
    uc_err err = UC_ERR_OK;

    while (executed < config_.max_instructions && !(dos_ && dos_->exited())) {
        const uint32_t eip = reg_read32(uc_, UC_X86_REG_EIP);
        const uint64_t batch = std::min(kSliceInsns, config_.max_instructions - executed);
        err = uc_emu_start(uc_, eip, 0, 0, batch);
        executed += batch;
        if (err != UC_ERR_OK || (dos_ && dos_->exited())) {
            break;
        }
        // Check if execution was stopped early by an unhandled interrupt
        const uint32_t after_eip = reg_read32(uc_, UC_X86_REG_EIP);
        if (after_eip == eip) {
            break;
        }
        inject_timer_irq();
    }

    if (err != UC_ERR_OK) {
        std::printf("[VM] Execution stopped with error: %s\n", uc_strerror(err));
    } else if (dos_ && dos_->exited()) {
        std::printf("[VM] Program exited normally (code %u, interrupts handled: %llu)\n",
                    dos_->exit_code(), static_cast<unsigned long long>(interrupt_count_));
    } else {
        std::printf("[VM] Execution paused (interrupts handled: %llu)\n",
                    static_cast<unsigned long long>(interrupt_count_));
    }
    dump_registers();

    // Quick check if GP2 has drawn anything into VGA Mode 13h framebuffer (0xA0000)
    std::vector<uint8_t> vga(320 * 200);
    uc_mem_read(uc_, 0x000A0000, vga.data(), vga.size());
    size_t non_zero = 0;
    for (uint8_t px : vga) {
        if (px != 0) non_zero++;
    }
    std::printf("[VGA] Non-zero pixels in 0xA0000 (320x200): %zu / %zu\n", non_zero, vga.size());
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
        uc_emu_stop(uc);
    }
}

uint32_t Gp2Vm::on_port_in(uc_engine* uc, uint32_t port, int size, void* user_data) {
    auto* vm = static_cast<Gp2Vm*>(user_data);
    // VGA Input Status Register 1 (toggle vertical retrace bit 3 & display enable bit 0)
    if (port == 0x03DA) {
        vm->vga_retrace_toggle_ ^= 0x09;
        return vm->vga_retrace_toggle_;
    }
    if (vm->config_.trace_io) {
        uint32_t eip = reg_read32(uc, UC_X86_REG_EIP);
        std::printf("[IO IN ] EIP=0x%08x  port=0x%04x size=%d\n", eip, port, size);
    }
    return 0;
}

void Gp2Vm::on_port_out(uc_engine* uc, uint32_t port, int size, uint32_t value, void* user_data) {
    auto* vm = static_cast<Gp2Vm*>(user_data);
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
