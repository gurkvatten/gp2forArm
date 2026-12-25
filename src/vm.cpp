#include "vm.hpp"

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
    if (uc_) {
        uc_close(uc_);
        uc_ = nullptr;
    }
}

void Gp2Vm::write_gdt_entry(uint16_t index, uint32_t base, uint32_t limit,
                            uint8_t access, uint8_t flags) {
    uint8_t desc[8]{};
    desc[0] = static_cast<uint8_t>(limit & 0xFF);
    desc[1] = static_cast<uint8_t>((limit >> 8) & 0xFF);
    desc[2] = static_cast<uint8_t>(base & 0xFF);
    desc[3] = static_cast<uint8_t>((base >> 8) & 0xFF);
    desc[4] = static_cast<uint8_t>((base >> 16) & 0xFF);
    desc[5] = access;
    desc[6] = static_cast<uint8_t>(((limit >> 16) & 0x0F) | ((flags & 0x0F) << 4));
    desc[7] = static_cast<uint8_t>((base >> 24) & 0xFF);

    check_uc(uc_mem_write(uc_, kGdtAddr + static_cast<uint64_t>(index) * 8, desc, sizeof(desc)),
             "uc_mem_write(GDT)");
}

void Gp2Vm::setup_psp_and_env() {
    // Minimal DOS Program Segment Prefix (PSP) at kPspAddr (256 bytes)
    uint8_t psp[256]{};
    psp[0x00] = 0xCD; // INT 20h
    psp[0x01] = 0x20;
    // Environment selector at PSP+0x2C
    psp[0x2C] = static_cast<uint8_t>(kSelEnv & 0xFF);
    psp[0x2D] = static_cast<uint8_t>((kSelEnv >> 8) & 0xFF);
    // Empty command line tail at PSP+0x80
    psp[0x80] = 0x00;
    psp[0x81] = '\r';
    check_uc(uc_mem_write(uc_, kPspAddr, psp, sizeof(psp)), "uc_mem_write(PSP)");

    // Minimal DOS environment block: key=value\0...\0\0 + word(1) + program path\0
    std::vector<uint8_t> env;
    auto push_str = [&](const char* s) {
        env.insert(env.end(), s, s + std::strlen(s) + 1);
    };
    push_str("PATH=C:\\GP2");
    push_str("COMSPEC=C:\\COMMAND.COM");
    env.push_back(0); // End of env strings
    env.push_back(1); // Additional string count (low)
    env.push_back(0); // Additional string count (high)
    push_str("C:\\GP2\\GP2.EXE");
    check_uc(uc_mem_write(uc_, kEnvAddr, env.data(), env.size()), "uc_mem_write(ENV)");
}

void Gp2Vm::setup_memory_and_gdt(const LeImage& image) {
    // Map conventional 1 MB, GDT/system 1 MB, and 32 MB extended RAM
    check_uc(uc_mem_map(uc_, kConvMemBase, kConvMemSize, UC_PROT_ALL), "map conv mem");
    check_uc(uc_mem_map(uc_, kGdtAddr, 0x00100000, UC_PROT_ALL), "map sys/GDT mem");
    check_uc(uc_mem_map(uc_, kExtMemBase, kExtMemSize, UC_PROT_ALL), "map ext mem");

    // Populate GDT
    uint32_t obj2_base = 0;
    for (const auto& obj : image.objects) {
        if (obj.is_executable() && !obj.is_32bit()) {
            obj2_base = obj.load_base;
            break;
        }
    }

    write_gdt_entry(0, 0, 0, 0, 0);                                   // 0x00: Null
    write_gdt_entry(1, 0x00000000, 0xFFFFF, 0x9A, 0xC);               // 0x08: 32-bit flat code
    write_gdt_entry(2, 0x00000000, 0xFFFFF, 0x92, 0xC);               // 0x10: 32-bit flat data
    write_gdt_entry(3, obj2_base, 0x0FFFF, 0x9A, 0x0);                // 0x18: 16-bit code (Obj 2)
    write_gdt_entry(4, kPspAddr, 0x000FF, 0x92, 0x4);                 // 0x20: PSP data
    write_gdt_entry(5, kEnvAddr, 0x00FFF, 0x92, 0x4);                 // 0x28: ENV data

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

    // Register Unicorn hooks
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

void Gp2Vm::run() {
    std::printf("[VM] Starting execution at EIP=0x%08x ESP=0x%08x (max %llu insns)\n",
                entry_eip_, initial_esp_, static_cast<unsigned long long>(config_.max_instructions));

    uint32_t eip = entry_eip_;
    uc_err err = uc_emu_start(uc_, eip, 0, 0, config_.max_instructions);
    if (err != UC_ERR_OK) {
        std::printf("[VM] Execution stopped with error: %s\n", uc_strerror(err));
    } else {
        std::printf("[VM] Execution paused cleanly (interrupts seen: %llu)\n",
                    static_cast<unsigned long long>(interrupt_count_));
    }
    dump_registers();
}

void Gp2Vm::dump_registers() const {
    uint32_t eax = 0, ebx = 0, ecx = 0, edx = 0;
    uint32_t esi = 0, edi = 0, ebp = 0, esp = 0, eip = 0, eflags = 0;
    uc_reg_read(uc_, UC_X86_REG_EAX, &eax);
    uc_reg_read(uc_, UC_X86_REG_EBX, &ebx);
    uc_reg_read(uc_, UC_X86_REG_ECX, &ecx);
    uc_reg_read(uc_, UC_X86_REG_EDX, &edx);
    uc_reg_read(uc_, UC_X86_REG_ESI, &esi);
    uc_reg_read(uc_, UC_X86_REG_EDI, &edi);
    uc_reg_read(uc_, UC_X86_REG_EBP, &ebp);
    uc_reg_read(uc_, UC_X86_REG_ESP, &esp);
    uc_reg_read(uc_, UC_X86_REG_EIP, &eip);
    uc_reg_read(uc_, UC_X86_REG_EFLAGS, &eflags);

    std::printf("  EIP=%08x  ESP=%08x  EBP=%08x  EFLAGS=%08x\n", eip, esp, ebp, eflags);
    std::printf("  EAX=%08x  EBX=%08x  ECX=%08x  EDX=%08x\n", eax, ebx, ecx, edx);
    std::printf("  ESI=%08x  EDI=%08x\n", esi, edi);
}

void Gp2Vm::on_interrupt(uc_engine* uc, uint32_t intno, void* user_data) {
    auto* vm = static_cast<Gp2Vm*>(user_data);
    vm->interrupt_count_++;

    uint32_t eip = 0, eax = 0, ebx = 0, ecx = 0, edx = 0;
    uc_reg_read(uc, UC_X86_REG_EIP, &eip);
    uc_reg_read(uc, UC_X86_REG_EAX, &eax);
    uc_reg_read(uc, UC_X86_REG_EBX, &ebx);
    uc_reg_read(uc, UC_X86_REG_ECX, &ecx);
    uc_reg_read(uc, UC_X86_REG_EDX, &edx);

    std::printf("[INT 0x%02x] EIP=0x%08x  AX=0x%04x (AH=0x%02x AL=0x%02x)  EBX=0x%08x  ECX=0x%08x  EDX=0x%08x\n",
                intno, eip, eax & 0xFFFF, (eax >> 8) & 0xFF, eax & 0xFF, ebx, ecx, edx);

    // Stop on first unhandled interrupt in Milestone 1 smoke test
    uc_emu_stop(uc);
}

uint32_t Gp2Vm::on_port_in(uc_engine* uc, uint32_t port, int size, void* user_data) {
    auto* vm = static_cast<Gp2Vm*>(user_data);
    if (vm->config_.trace_io) {
        uint32_t eip = 0;
        uc_reg_read(uc, UC_X86_REG_EIP, &eip);
        std::printf("[IO IN ] EIP=0x%08x  port=0x%04x size=%d\n", eip, port, size);
    }
    return 0;
}

void Gp2Vm::on_port_out(uc_engine* uc, uint32_t port, int size, uint32_t value, void* user_data) {
    auto* vm = static_cast<Gp2Vm*>(user_data);
    if (vm->config_.trace_io) {
        uint32_t eip = 0;
        uc_reg_read(uc, UC_X86_REG_EIP, &eip);
        std::printf("[IO OUT] EIP=0x%08x  port=0x%04x size=%d val=0x%x\n", eip, port, size, value);
    }
}

bool Gp2Vm::on_unmapped_mem(uc_engine* uc, uc_mem_type type, uint64_t address,
                            int size, int64_t value, void* user_data) {
    (void)user_data;
    uint32_t eip = 0;
    uc_reg_read(uc, UC_X86_REG_EIP, &eip);
    std::printf("[MEM UNMAPPED] type=%d EIP=0x%08x addr=0x%08llx size=%d val=0x%llx\n",
                static_cast<int>(type), eip,
                static_cast<unsigned long long>(address), size,
                static_cast<unsigned long long>(value));
    return false;
}

} // namespace gp2
