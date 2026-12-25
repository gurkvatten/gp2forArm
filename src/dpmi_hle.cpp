#include "dpmi_hle.hpp"
#include "hle_common.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace gp2 {

namespace {

uint32_t align_up(uint32_t val, uint32_t align) {
    return (val + align - 1u) & ~(align - 1u);
}

} // namespace

DpmiHle::DpmiHle(uc_engine* uc, uint32_t gdt_addr,
                 uint32_t conv_heap_base, uint32_t conv_heap_end,
                 uint32_t ext_heap_base, uint32_t ext_heap_end)
    : uc_(uc),
      gdt_addr_(gdt_addr),
      conv_cursor_(conv_heap_base),
      conv_end_(conv_heap_end),
      ext_cursor_(ext_heap_base),
      ext_end_(ext_heap_end) {
    // Reserve null descriptor
    gdt_[0].in_use = true;
}

void DpmiHle::flush_gdt_entry(uint16_t index) {
    const auto& e = gdt_[index];
    uint32_t encoded_limit = e.limit;
    uint8_t flags = e.flags;
    if (encoded_limit > 0xFFFFFu) {
        encoded_limit >>= 12;
        flags |= 0x08; // 4KB granularity
    }
    uint8_t desc[8]{};
    desc[0] = static_cast<uint8_t>(encoded_limit & 0xFF);
    desc[1] = static_cast<uint8_t>((encoded_limit >> 8) & 0xFF);
    desc[2] = static_cast<uint8_t>(e.base & 0xFF);
    desc[3] = static_cast<uint8_t>((e.base >> 8) & 0xFF);
    desc[4] = static_cast<uint8_t>((e.base >> 16) & 0xFF);
    desc[5] = e.access;
    desc[6] = static_cast<uint8_t>(((encoded_limit >> 16) & 0x0F) | ((flags & 0x0F) << 4));
    desc[7] = static_cast<uint8_t>((e.base >> 24) & 0xFF);

    uc_mem_write(uc_, gdt_addr_ + static_cast<uint64_t>(index) * 8, desc, sizeof(desc));
}

void DpmiHle::register_gdt_entry(uint16_t index, uint32_t base, uint32_t limit,
                                 uint8_t access, uint8_t flags) {
    if (index >= kMaxGdtEntries) return;
    gdt_[index] = {base, limit, access, flags, true};
    flush_gdt_entry(index);
}

uint32_t DpmiHle::selector_base(uint16_t selector) const {
    const uint16_t idx = selector >> 3;
    if (idx < kMaxGdtEntries && gdt_[idx].in_use) {
        return gdt_[idx].base;
    }
    return 0;
}

uint16_t DpmiHle::alloc_selector(uint32_t base, uint32_t limit, uint8_t access, uint8_t flags) {
    for (uint16_t i = 8; i < kMaxGdtEntries; ++i) {
        if (!gdt_[i].in_use) {
            register_gdt_entry(i, base, limit, access, flags);
            return static_cast<uint16_t>(i << 3);
        }
    }
    return 0;
}

bool DpmiHle::handle_int31() {
    const uint16_t ax = reg_read16(uc_, UC_X86_REG_EAX);
    const uint16_t bx = reg_read16(uc_, UC_X86_REG_EBX);
    const uint16_t cx = reg_read16(uc_, UC_X86_REG_ECX);
    const uint16_t dx = reg_read16(uc_, UC_X86_REG_EDX);

    switch (ax) {
        case 0x0000: { // Allocate LDT/GDT descriptors (CX = count)
            if (cx == 0) {
                set_cf(uc_, true);
                return true;
            }
            for (uint16_t i = 8; i + cx <= kMaxGdtEntries; ++i) {
                bool ok = true;
                for (uint16_t j = 0; j < cx; ++j) {
                    if (gdt_[i + j].in_use) { ok = false; break; }
                }
                if (ok) {
                    for (uint16_t j = 0; j < cx; ++j) {
                        register_gdt_entry(i + j, 0, 0xFFFF, 0x92, 0x04);
                    }
                    set_ax(uc_, static_cast<uint16_t>(i << 3));
                    set_cf(uc_, false);
                    return true;
                }
            }
            set_ax(uc_, 0x8011);
            set_cf(uc_, true);
            return true;
        }
        case 0x0001: { // Free descriptor (BX = selector)
            const uint16_t idx = bx >> 3;
            if (idx >= 8 && idx < kMaxGdtEntries) {
                gdt_[idx].in_use = false;
            }
            set_cf(uc_, false);
            return true;
        }
        case 0x0002: { // Segment to descriptor (BX = real-mode segment)
            auto it = seg_to_sel_.find(bx);
            if (it != seg_to_sel_.end()) {
                set_ax(uc_, it->second);
                set_cf(uc_, false);
                return true;
            }
            uint16_t sel = alloc_selector(static_cast<uint32_t>(bx) << 4, 0xFFFF, 0x92, 0x04);
            if (sel == 0) {
                set_ax(uc_, 0x8011);
                set_cf(uc_, true);
                return true;
            }
            seg_to_sel_[bx] = sel;
            set_ax(uc_, sel);
            set_cf(uc_, false);
            return true;
        }
        case 0x0003: { // Get selector increment value
            set_ax(uc_, 8);
            set_cf(uc_, false);
            return true;
        }
        case 0x0006: { // Get segment base address (BX = selector -> CX:DX)
            const uint32_t base = selector_base(bx);
            set_cx(uc_, static_cast<uint16_t>((base >> 16) & 0xFFFF));
            set_dx(uc_, static_cast<uint16_t>(base & 0xFFFF));
            set_cf(uc_, false);
            return true;
        }
        case 0x0007: { // Set segment base address (BX = selector, CX:DX = base)
            const uint16_t idx = bx >> 3;
            if (idx < kMaxGdtEntries && gdt_[idx].in_use) {
                gdt_[idx].base = (static_cast<uint32_t>(cx) << 16) | dx;
                flush_gdt_entry(idx);
                set_cf(uc_, false);
            } else {
                set_ax(uc_, 0x8022);
                set_cf(uc_, true);
            }
            return true;
        }
        case 0x0008: { // Set segment limit (BX = selector, CX:DX = limit)
            const uint16_t idx = bx >> 3;
            if (idx < kMaxGdtEntries && gdt_[idx].in_use) {
                gdt_[idx].limit = (static_cast<uint32_t>(cx) << 16) | dx;
                flush_gdt_entry(idx);
                set_cf(uc_, false);
            } else {
                set_ax(uc_, 0x8022);
                set_cf(uc_, true);
            }
            return true;
        }
        case 0x0009: { // Set descriptor access rights (BX = selector, CX = rights)
            const uint16_t idx = bx >> 3;
            if (idx < kMaxGdtEntries && gdt_[idx].in_use) {
                gdt_[idx].access = static_cast<uint8_t>(cx & 0xFF);
                gdt_[idx].flags = static_cast<uint8_t>((cx >> 12) & 0x0F);
                flush_gdt_entry(idx);
                set_cf(uc_, false);
            } else {
                set_ax(uc_, 0x8022);
                set_cf(uc_, true);
            }
            return true;
        }
        case 0x0100: { // Allocate DOS memory block (BX = paragraphs)
            const uint32_t bytes = static_cast<uint32_t>(bx) * 16u;
            const uint32_t aligned = align_up(conv_cursor_, 16u);
            if (aligned + bytes > conv_end_) {
                set_ax(uc_, 0x0008); // Insufficient memory
                set_bx(uc_, static_cast<uint16_t>((conv_end_ - aligned) / 16u));
                set_cf(uc_, true);
                return true;
            }
            const uint16_t rm_seg = static_cast<uint16_t>(aligned >> 4);
            const uint16_t sel = alloc_selector(aligned, std::max<uint32_t>(bytes, 16u) - 1u, 0x92, 0x04);
            conv_cursor_ = aligned + std::max<uint32_t>(bytes, 16u);
            conv_blocks_[sel] = {aligned, bytes, sel};
            set_ax(uc_, rm_seg);
            set_dx(uc_, sel);
            set_cf(uc_, false);
            return true;
        }
        case 0x0101: { // Free DOS memory block (DX = selector)
            conv_blocks_.erase(dx);
            const uint16_t idx = dx >> 3;
            if (idx >= 8 && idx < kMaxGdtEntries) gdt_[idx].in_use = false;
            set_cf(uc_, false);
            return true;
        }
        case 0x0200: { // Get real-mode interrupt vector (BL = intno -> CX:DX)
            const uint8_t intno = static_cast<uint8_t>(bx & 0xFF);
            set_cx(uc_, rm_vectors_[intno].segment);
            set_dx(uc_, rm_vectors_[intno].offset);
            set_cf(uc_, false);
            return true;
        }
        case 0x0201: { // Set real-mode interrupt vector (BL = intno, CX:DX)
            const uint8_t intno = static_cast<uint8_t>(bx & 0xFF);
            rm_vectors_[intno] = {cx, dx};
            set_cf(uc_, false);
            return true;
        }
        case 0x0204: { // Get protected-mode interrupt vector (BL = intno -> CX:EDX)
            const uint8_t intno = static_cast<uint8_t>(bx & 0xFF);
            set_cx(uc_, pm_vectors_[intno].selector);
            reg_write32(uc_, UC_X86_REG_EDX, pm_vectors_[intno].offset);
            set_cf(uc_, false);
            return true;
        }
        case 0x0205: { // Set protected-mode interrupt vector (BL = intno, CX:EDX)
            const uint8_t intno = static_cast<uint8_t>(bx & 0xFF);
            pm_vectors_[intno] = {cx, reg_read32(uc_, UC_X86_REG_EDX)};
            set_cf(uc_, false);
            return true;
        }
        case 0x0300: { // Simulate Real Mode Interrupt (BL = intno, ES:EDI = RMCS)
            const uint8_t intno = static_cast<uint8_t>(bx & 0xFF);
            const uint16_t es = reg_read16(uc_, UC_X86_REG_ES);
            const uint32_t edi = reg_read32(uc_, UC_X86_REG_EDI);
            const uint32_t rmcs_addr = selector_base(es) + edi;

            DpmiRmcs rmcs{};
            uc_mem_read(uc_, rmcs_addr, &rmcs, sizeof(rmcs));

            bool handled = false;
            if (rm_int_handler_) {
                handled = rm_int_handler_(intno, rmcs);
            }
            if (!handled) {
                std::printf("[DPMI 0300h] Unhandled RM INT 0x%02x AX=0x%04x BX=0x%04x CX=0x%04x DX=0x%04x ES=0x%04x DI=0x%04x\n",
                            intno, rmcs.eax & 0xFFFF, rmcs.ebx & 0xFFFF, rmcs.ecx & 0xFFFF,
                            rmcs.edx & 0xFFFF, rmcs.es, rmcs.edi & 0xFFFF);
                rmcs.flags |= 1u; // CF=1
            }
            uc_mem_write(uc_, rmcs_addr, &rmcs, sizeof(rmcs));
            set_cf(uc_, false);
            return true;
        }
        case 0x0400: { // Get DPMI Version
            set_ax(uc_, 0x005A); // 0.90
            set_bx(uc_, 0x0005); // 32-bit, virtual memory supported
            set_cx(uc_, 0x0004); // CL = 4 (486)
            set_dx(uc_, 0x0870); // PIC master 0x08, slave 0x70
            set_cf(uc_, false);
            return true;
        }
        case 0x0500: { // Get Free Memory Information (ES:EDI -> 48-byte struct)
            const uint16_t es = reg_read16(uc_, UC_X86_REG_ES);
            const uint32_t edi = reg_read32(uc_, UC_X86_REG_EDI);
            const uint32_t addr = selector_base(es) + edi;
            const uint32_t avail = (ext_end_ > ext_cursor_) ? (ext_end_ - ext_cursor_) : 0;
            const uint32_t pages = avail / 4096u;

            uint32_t info[12];
            for (int i = 0; i < 12; ++i) info[i] = 0xFFFFFFFFu;
            info[0] = avail; // Largest available block in bytes
            info[1] = pages; // Maximum unlocked page allocation
            info[2] = pages; // Maximum locked page allocation
            info[3] = pages; // Linear address space size in pages
            info[4] = pages; // Total unlocked pages
            info[5] = pages; // Total free pages
            info[6] = pages; // Total physical pages
            info[7] = pages; // Free linear address space in pages
            info[8] = 0;     // Paging file size
            uc_mem_write(uc_, addr, info, sizeof(info));
            set_cf(uc_, false);
            return true;
        }
        case 0x0501: { // Allocate Memory Block (BX:CX = size -> BX:CX = addr, SI:DI = handle)
            const uint32_t size = (static_cast<uint32_t>(bx) << 16) | cx;
            const uint32_t addr = align_up(ext_cursor_, 4096u);
            if (size == 0 || addr + size > ext_end_) {
                set_ax(uc_, 0x8013);
                set_cf(uc_, true);
                return true;
            }
            const uint32_t handle = next_handle_++;
            ext_cursor_ = align_up(addr + size, 4096u);
            ext_blocks_[handle] = {addr, size, 0};

            set_bx(uc_, static_cast<uint16_t>((addr >> 16) & 0xFFFF));
            set_cx(uc_, static_cast<uint16_t>(addr & 0xFFFF));
            reg_write32(uc_, UC_X86_REG_ESI, (handle >> 16) & 0xFFFF);
            reg_write32(uc_, UC_X86_REG_EDI, handle & 0xFFFF);
            set_cf(uc_, false);
            return true;
        }
        case 0x0502: { // Free Memory Block (SI:DI = handle)
            const uint32_t handle = (static_cast<uint32_t>(reg_read16(uc_, UC_X86_REG_ESI)) << 16) |
                                    reg_read16(uc_, UC_X86_REG_EDI);
            ext_blocks_.erase(handle);
            set_cf(uc_, false);
            return true;
        }
        case 0x0503: { // Resize Memory Block (BX:CX = new size, SI:DI = handle)
            const uint32_t new_size = (static_cast<uint32_t>(bx) << 16) | cx;
            const uint32_t handle = (static_cast<uint32_t>(reg_read16(uc_, UC_X86_REG_ESI)) << 16) |
                                    reg_read16(uc_, UC_X86_REG_EDI);
            auto it = ext_blocks_.find(handle);
            if (it == ext_blocks_.end()) {
                set_ax(uc_, 0x8023);
                set_cf(uc_, true);
                return true;
            }
            if (new_size <= it->second.size) {
                it->second.size = new_size;
                set_bx(uc_, static_cast<uint16_t>((it->second.addr >> 16) & 0xFFFF));
                set_cx(uc_, static_cast<uint16_t>(it->second.addr & 0xFFFF));
                set_cf(uc_, false);
                return true;
            }
            // Relocate to fresh block
            const uint32_t new_addr = align_up(ext_cursor_, 4096u);
            if (new_addr + new_size > ext_end_) {
                set_ax(uc_, 0x8013);
                set_cf(uc_, true);
                return true;
            }
            std::vector<uint8_t> tmp(it->second.size);
            uc_mem_read(uc_, it->second.addr, tmp.data(), tmp.size());
            uc_mem_write(uc_, new_addr, tmp.data(), tmp.size());
            ext_cursor_ = align_up(new_addr + new_size, 4096u);
            it->second.addr = new_addr;
            it->second.size = new_size;
            set_bx(uc_, static_cast<uint16_t>((new_addr >> 16) & 0xFFFF));
            set_cx(uc_, static_cast<uint16_t>(new_addr & 0xFFFF));
            set_cf(uc_, false);
            return true;
        }
        case 0x0600: // Lock Linear Region
        case 0x0601: // Unlock Linear Region
            set_cf(uc_, false);
            return true;
        case 0x0800: { // Physical Address Mapping (BX:CX = phys, SI:DI = size -> BX:CX = linear)
            // Identity-map physical addresses (e.g. VGA/VESA LFB)
            set_cf(uc_, false);
            return true;
        }
        default:
            std::printf("[DPMI] Unhandled INT 31h AX=0x%04x BX=0x%04x CX=0x%04x DX=0x%04x\n",
                        ax, bx, cx, dx);
            set_cf(uc_, true);
            return false;
    }
}

} // namespace gp2
