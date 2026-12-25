#pragma once

#include <cstdint>
#include <string>
#include <unicorn/unicorn.h>

namespace gp2 {

inline uint32_t reg_read32(uc_engine* uc, int reg) {
    uint32_t val = 0;
    uc_reg_read(uc, reg, &val);
    return val;
}

inline void reg_write32(uc_engine* uc, int reg, uint32_t val) {
    uc_reg_write(uc, reg, &val);
}

inline uint16_t reg_read16(uc_engine* uc, int reg) {
    return static_cast<uint16_t>(reg_read32(uc, reg) & 0xFFFF);
}

inline void set_ax(uc_engine* uc, uint16_t val) {
    uint32_t eax = reg_read32(uc, UC_X86_REG_EAX);
    eax = (eax & 0xFFFF0000u) | val;
    reg_write32(uc, UC_X86_REG_EAX, eax);
}

inline void set_al(uc_engine* uc, uint8_t val) {
    uint32_t eax = reg_read32(uc, UC_X86_REG_EAX);
    eax = (eax & 0xFFFFFF00u) | val;
    reg_write32(uc, UC_X86_REG_EAX, eax);
}

inline void set_ah(uc_engine* uc, uint8_t val) {
    uint32_t eax = reg_read32(uc, UC_X86_REG_EAX);
    eax = (eax & 0xFFFF00FFu) | (static_cast<uint32_t>(val) << 8);
    reg_write32(uc, UC_X86_REG_EAX, eax);
}

inline void set_bx(uc_engine* uc, uint16_t val) {
    uint32_t ebx = reg_read32(uc, UC_X86_REG_EBX);
    ebx = (ebx & 0xFFFF0000u) | val;
    reg_write32(uc, UC_X86_REG_EBX, ebx);
}

inline void set_cx(uc_engine* uc, uint16_t val) {
    uint32_t ecx = reg_read32(uc, UC_X86_REG_ECX);
    ecx = (ecx & 0xFFFF0000u) | val;
    reg_write32(uc, UC_X86_REG_ECX, ecx);
}

inline void set_dx(uc_engine* uc, uint16_t val) {
    uint32_t edx = reg_read32(uc, UC_X86_REG_EDX);
    edx = (edx & 0xFFFF0000u) | val;
    reg_write32(uc, UC_X86_REG_EDX, edx);
}

inline void set_cf(uc_engine* uc, bool carry) {
    uint32_t eflags = reg_read32(uc, UC_X86_REG_EFLAGS);
    if (carry) {
        eflags |= 1u;
    } else {
        eflags &= ~1u;
    }
    reg_write32(uc, UC_X86_REG_EFLAGS, eflags);
}

inline uint8_t mem_read8(uc_engine* uc, uint32_t addr) {
    uint8_t v = 0;
    uc_mem_read(uc, addr, &v, 1);
    return v;
}

inline uint16_t mem_read16(uc_engine* uc, uint32_t addr) {
    uint8_t b[2]{};
    uc_mem_read(uc, addr, b, 2);
    return static_cast<uint16_t>(b[0]) | (static_cast<uint16_t>(b[1]) << 8);
}

inline uint32_t mem_read32(uc_engine* uc, uint32_t addr) {
    uint8_t b[4]{};
    uc_mem_read(uc, addr, b, 4);
    return static_cast<uint32_t>(b[0]) |
           (static_cast<uint32_t>(b[1]) << 8) |
           (static_cast<uint32_t>(b[2]) << 16) |
           (static_cast<uint32_t>(b[3]) << 24);
}

inline void mem_write8(uc_engine* uc, uint32_t addr, uint8_t v) {
    uc_mem_write(uc, addr, &v, 1);
}

inline void mem_write16(uc_engine* uc, uint32_t addr, uint16_t v) {
    uint8_t b[2] = {
        static_cast<uint8_t>(v & 0xFF),
        static_cast<uint8_t>((v >> 8) & 0xFF),
    };
    uc_mem_write(uc, addr, b, 2);
}

inline void mem_write32(uc_engine* uc, uint32_t addr, uint32_t v) {
    uint8_t b[4] = {
        static_cast<uint8_t>(v & 0xFF),
        static_cast<uint8_t>((v >> 8) & 0xFF),
        static_cast<uint8_t>((v >> 16) & 0xFF),
        static_cast<uint8_t>((v >> 24) & 0xFF),
    };
    uc_mem_write(uc, addr, b, 4);
}

inline std::string mem_read_cstr(uc_engine* uc, uint32_t addr, size_t max_len = 512) {
    std::string out;
    out.reserve(64);
    for (size_t i = 0; i < max_len; ++i) {
        uint8_t ch = 0;
        if (uc_mem_read(uc, addr + static_cast<uint32_t>(i), &ch, 1) != UC_ERR_OK) break;
        if (ch == 0) break;
        out.push_back(static_cast<char>(ch));
    }
    return out;
}

} // namespace gp2
