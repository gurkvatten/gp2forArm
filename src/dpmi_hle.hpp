#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <unordered_map>
#include <unicorn/unicorn.h>

namespace gp2 {

// DPMI Real Mode Call Structure (50 bytes, used by INT 31h AX=0300h)
struct __attribute__((packed)) DpmiRmcs {
    uint32_t edi;
    uint32_t esi;
    uint32_t ebp;
    uint32_t reserved;
    uint32_t ebx;
    uint32_t edx;
    uint32_t ecx;
    uint32_t eax;
    uint16_t flags;
    uint16_t es;
    uint16_t ds;
    uint16_t fs;
    uint16_t gs;
    uint16_t ip;
    uint16_t cs;
    uint16_t sp;
    uint16_t ss;
};
static_assert(sizeof(DpmiRmcs) == 50, "DpmiRmcs must be 50 bytes");

struct GdtDescriptorInfo {
    uint32_t base = 0;
    uint32_t limit = 0;
    uint8_t access = 0x92;
    uint8_t flags = 0x0C;
    bool in_use = false;
};

struct PmVector {
    uint16_t selector = 0;
    uint32_t offset = 0;
};

struct RmVector {
    uint16_t segment = 0;
    uint16_t offset = 0;
};

class DpmiHle {
public:
    using RealModeIntHandler = std::function<bool(uint8_t intno, DpmiRmcs& rmcs)>;

    DpmiHle(uc_engine* uc, uint32_t gdt_addr, uint32_t conv_heap_base, uint32_t conv_heap_end,
            uint32_t ext_heap_base, uint32_t ext_heap_end);

    // Register a fixed GDT entry (0..5) set up by the VM
    void register_gdt_entry(uint16_t index, uint32_t base, uint32_t limit,
                            uint8_t access, uint8_t flags);

    // Resolve selector base (returns 0 for flat selectors)
    uint32_t selector_base(uint16_t selector) const;

    // Allocate a new GDT selector with given base/limit
    uint16_t alloc_selector(uint32_t base, uint32_t limit, uint8_t access = 0x92, uint8_t flags = 0x0C);

    // Interrupt vector accessors (shared with INT 21h AH=25h/35h)
    PmVector get_pm_vector(uint8_t intno) const { return pm_vectors_[intno]; }
    void set_pm_vector(uint8_t intno, uint16_t sel, uint32_t off) {
        pm_vectors_[intno] = {sel, off};
    }
    RmVector get_rm_vector(uint8_t intno) const { return rm_vectors_[intno]; }
    void set_rm_vector(uint8_t intno, uint16_t seg, uint16_t off) { rm_vectors_[intno] = {seg, off}; }

    void set_real_mode_int_handler(RealModeIntHandler handler) { rm_int_handler_ = std::move(handler); }

    // Handles INT 31h; returns true if handled.
    bool handle_int31();

private:
    void flush_gdt_entry(uint16_t index);

    struct MemBlock {
        uint32_t addr = 0;
        uint32_t size = 0;
        uint16_t selector = 0; // For DOS conventional blocks
    };

    uc_engine* uc_ = nullptr;
    uint32_t gdt_addr_ = 0;
    uint32_t conv_cursor_ = 0;
    uint32_t conv_end_ = 0;
    uint32_t ext_cursor_ = 0;
    uint32_t ext_end_ = 0;

    static constexpr uint16_t kMaxGdtEntries = 1024;
    std::array<GdtDescriptorInfo, kMaxGdtEntries> gdt_{};
    std::unordered_map<uint16_t, uint16_t> seg_to_sel_;
    std::unordered_map<uint32_t, MemBlock> ext_blocks_;
    std::unordered_map<uint16_t, MemBlock> conv_blocks_;
    uint32_t next_handle_ = 0x1000;

    std::array<PmVector, 256> pm_vectors_{};
    std::array<RmVector, 256> rm_vectors_{};
    RealModeIntHandler rm_int_handler_;
};

} // namespace gp2
