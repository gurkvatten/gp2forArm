#include "le_loader.hpp"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <stdexcept>

namespace gp2 {

namespace {

uint16_t read_u16(const std::vector<uint8_t>& buf, size_t off) {
    if (off + 2 > buf.size()) {
        throw std::runtime_error("LE parse out of bounds (u16)");
    }
    return static_cast<uint16_t>(buf[off]) |
           (static_cast<uint16_t>(buf[off + 1]) << 8);
}

int16_t read_i16(const std::vector<uint8_t>& buf, size_t off) {
    return static_cast<int16_t>(read_u16(buf, off));
}

uint32_t read_u32(const std::vector<uint8_t>& buf, size_t off) {
    if (off + 4 > buf.size()) {
        throw std::runtime_error("LE parse out of bounds (u32)");
    }
    return static_cast<uint32_t>(buf[off]) |
           (static_cast<uint32_t>(buf[off + 1]) << 8) |
           (static_cast<uint32_t>(buf[off + 2]) << 16) |
           (static_cast<uint32_t>(buf[off + 3]) << 24);
}

void write_u16(std::vector<uint8_t>& buf, size_t off, uint16_t val) {
    if (off + 2 > buf.size()) {
        return; // Fixups may straddle end-of-page boundary in rare cases; guarded below
    }
    buf[off] = static_cast<uint8_t>(val & 0xFF);
    buf[off + 1] = static_cast<uint8_t>((val >> 8) & 0xFF);
}

void write_u32(std::vector<uint8_t>& buf, size_t off, uint32_t val) {
    if (off + 4 > buf.size()) {
        return;
    }
    buf[off] = static_cast<uint8_t>(val & 0xFF);
    buf[off + 1] = static_cast<uint8_t>((val >> 8) & 0xFF);
    buf[off + 2] = static_cast<uint8_t>((val >> 16) & 0xFF);
    buf[off + 3] = static_cast<uint8_t>((val >> 24) & 0xFF);
}

uint32_t align_up(uint32_t value, uint32_t alignment) {
    if (alignment == 0) return value;
    return (value + alignment - 1) & ~(alignment - 1);
}

struct LeLocation {
    uint32_t mz_base = 0;   // Start of the MZ container that owns this LE (0 for standalone, >0 for DOS/4GW BW bound)
    uint32_t le_offset = 0; // File offset of the "LE\0\0" header
};

LeLocation find_le_header(const std::vector<uint8_t>& file) {
    if (file.size() < 0x40 || file[0] != 'M' || file[1] != 'Z') {
        throw std::runtime_error("Not a valid MZ/DOS executable");
    }

    // Walk MZ -> optional DOS/4GW "BW" extender stub -> inner MZ -> LE
    uint32_t mz_base = 0;
    for (int depth = 0; depth < 4; ++depth) {
        if (mz_base + 0x40 > file.size() || file[mz_base] != 'M' || file[mz_base + 1] != 'Z') {
            break;
        }
        // Check if MZ e_lfanew points directly to "LE\0\0"
        const uint32_t lfanew = read_u32(file, mz_base + 0x3C);
        const uint64_t cand = static_cast<uint64_t>(mz_base) + lfanew;
        if (cand + 0xC4 <= file.size() &&
            file[cand] == 'L' && file[cand + 1] == 'E' &&
            file[cand + 2] == 0 && file[cand + 3] == 0) {
            return {mz_base, static_cast<uint32_t>(cand)};
        }

        // Otherwise check for a DOS/4GW "BW" header right after the MZ image
        const uint16_t e_cblp = read_u16(file, mz_base + 2);
        const uint16_t e_cp = read_u16(file, mz_base + 4);
        const uint32_t mz_size = static_cast<uint32_t>(e_cp) * 512u - (e_cblp ? (512u - e_cblp) : 0u);
        const uint32_t bw_off = mz_base + mz_size;
        if (bw_off + 0x24 <= file.size() && file[bw_off] == 'B' && file[bw_off + 1] == 'W') {
            const uint32_t next_rel = read_u32(file, bw_off + 0x20);
            if (next_rel == 0 || bw_off + next_rel >= file.size()) {
                break;
            }
            mz_base = bw_off + next_rel;
            continue;
        }
        break;
    }

    throw std::runtime_error("Could not locate embedded LE header in executable");
}

} // namespace

uint32_t LeImage::entry_eip() const {
    if (eip_object == 0 || eip_object > objects.size()) return 0;
    return objects[eip_object - 1].load_base + eip_offset;
}

uint32_t LeImage::initial_esp() const {
    if (esp_object == 0 || esp_object > objects.size()) return 0;
    return objects[esp_object - 1].load_base + esp_offset;
}

LeImage load_le_executable(const std::filesystem::path& exe_path,
                           const LeLoadOptions& opts) {
    std::ifstream ifs(exe_path, std::ios::binary | std::ios::ate);
    if (!ifs) {
        throw std::runtime_error("Failed to open executable: " + exe_path.string());
    }
    const auto file_size = static_cast<size_t>(ifs.tellg());
    ifs.seekg(0, std::ios::beg);
    std::vector<uint8_t> file(file_size);
    if (!ifs.read(reinterpret_cast<char*>(file.data()), static_cast<std::streamsize>(file_size))) {
        throw std::runtime_error("Failed to read executable: " + exe_path.string());
    }

    LeImage img;
    const LeLocation loc = find_le_header(file);
    const uint32_t le = loc.le_offset;
    img.le_header_offset = le;

    img.num_pages = read_u32(file, le + 0x14);
    img.eip_object = read_u32(file, le + 0x18);
    img.eip_offset = read_u32(file, le + 0x1C);
    img.esp_object = read_u32(file, le + 0x20);
    img.esp_offset = read_u32(file, le + 0x24);
    img.page_size = read_u32(file, le + 0x28);
    img.last_page_size = read_u32(file, le + 0x2C);

    const uint32_t obj_tbl_off = read_u32(file, le + 0x40);
    const uint32_t obj_cnt = read_u32(file, le + 0x44);
    const uint32_t obj_page_tbl_off = read_u32(file, le + 0x48);
    const uint32_t fixup_page_tbl_off = read_u32(file, le + 0x68);
    const uint32_t fixup_rec_tbl_off = read_u32(file, le + 0x6C);
    // Data pages offset in the LE header is relative to the owning MZ container
    const uint32_t data_pages_off = loc.mz_base + read_u32(file, le + 0x80);

    // 1. Parse object table and assign relocated base addresses & selectors
    uint32_t next_base = opts.base_address;
    img.objects.reserve(obj_cnt);

    for (uint32_t i = 0; i < obj_cnt; ++i) {
        const size_t entry = le + obj_tbl_off + i * 24;
        LeObject obj;
        obj.index = i + 1;
        obj.virtual_size = read_u32(file, entry + 0);
        obj.orig_base = read_u32(file, entry + 4);
        obj.flags = read_u32(file, entry + 8);
        obj.page_index = read_u32(file, entry + 12);
        obj.page_count = read_u32(file, entry + 16);

        obj.load_base = next_base;
        next_base = align_up(next_base + obj.virtual_size, opts.object_align);

        if (obj.is_executable()) {
            obj.selector = obj.is_32bit() ? opts.code32_selector : opts.code16_selector;
        } else {
            obj.selector = opts.data32_selector;
        }

        // Allocate zero-initialized memory for the full virtual size
        obj.data.assign(obj.virtual_size, 0);

        // 2. Copy raw pages belonging to this object
        for (uint32_t p = 0; p < obj.page_count; ++p) {
            const uint32_t global_page = (obj.page_index - 1) + p; // 0-based
            const size_t pte_off = le + obj_page_tbl_off + global_page * 4;
            const uint32_t high = (static_cast<uint32_t>(file[pte_off]) << 8) |
                                  static_cast<uint32_t>(file[pte_off + 1]);
            const uint32_t low = static_cast<uint32_t>(file[pte_off + 2]);
            const uint8_t page_flags = file[pte_off + 3];

            if (page_flags != 0) {
                throw std::runtime_error("Unsupported LE object page flag: " + std::to_string(page_flags));
            }

            // LE page table stores 1-based physical page number
            const uint32_t phys_page = ((high << 8) | low);
            if (phys_page == 0) continue;

            const size_t src_off = static_cast<size_t>(data_pages_off) +
                                   static_cast<size_t>(phys_page - 1) * img.page_size;
            const size_t dst_off = static_cast<size_t>(p) * img.page_size;
            size_t copy_len = (phys_page == img.num_pages && img.last_page_size > 0)
                                  ? img.last_page_size
                                  : img.page_size;

            if (dst_off < obj.data.size()) {
                copy_len = std::min(copy_len, obj.data.size() - dst_off);
                if (src_off + copy_len > file.size()) {
                    throw std::runtime_error("LE data page out of file bounds");
                }
                std::memcpy(obj.data.data() + dst_off, file.data() + src_off, copy_len);
            }
        }

        img.objects.push_back(std::move(obj));
    }

    // 3. Apply LE fixups page by page
    std::vector<uint32_t> fixup_page_offsets(img.num_pages + 1);
    for (uint32_t i = 0; i <= img.num_pages; ++i) {
        fixup_page_offsets[i] = read_u32(file, le + fixup_page_tbl_off + i * 4);
    }

    for (auto& obj : img.objects) {
        for (uint32_t p = 0; p < obj.page_count; ++p) {
            const uint32_t global_page = (obj.page_index - 1) + p;
            size_t cur = le + fixup_rec_tbl_off + fixup_page_offsets[global_page];
            const size_t end = le + fixup_rec_tbl_off + fixup_page_offsets[global_page + 1];

            while (cur < end) {
                const uint8_t src = file[cur++];
                const uint8_t flg = file[cur++];

                const uint8_t src_type = src & 0x0F;
                const bool is_list = (src & 0x20) != 0;
                const uint8_t tgt_type = flg & 0x03;
                const bool is_32off = (flg & 0x10) != 0;
                const bool is_16obj = (flg & 0x40) != 0;

                if (tgt_type != 0) {
                    throw std::runtime_error("Unsupported non-internal LE fixup target type");
                }

                uint8_t list_count = 1;
                int16_t single_srcoff = 0;
                if (is_list) {
                    list_count = file[cur++];
                } else {
                    single_srcoff = read_i16(file, cur);
                    cur += 2;
                }

                uint16_t target_obj_num = 0;
                if (is_16obj) {
                    target_obj_num = read_u16(file, cur);
                    cur += 2;
                } else {
                    target_obj_num = file[cur++];
                }

                uint32_t target_offset = 0;
                if (src_type != 0x02) { // 16-bit selector fixup has no target offset
                    if (is_32off) {
                        target_offset = read_u32(file, cur);
                        cur += 4;
                    } else {
                        target_offset = read_u16(file, cur);
                        cur += 2;
                    }
                }

                if (target_obj_num == 0 || target_obj_num > img.objects.size()) {
                    throw std::runtime_error("LE fixup references invalid object index");
                }
                const LeObject& target_obj = img.objects[target_obj_num - 1];

                auto apply_one = [&](int16_t srcoff) {
                    const int64_t patch_off = static_cast<int64_t>(p) * img.page_size + srcoff;
                    if (patch_off < 0 || static_cast<size_t>(patch_off) >= obj.data.size()) {
                        return;
                    }
                    const auto off = static_cast<size_t>(patch_off);
                    switch (src_type) {
                        case 0x02: // 16-bit selector
                            write_u16(obj.data, off, target_obj.selector);
                            break;
                        case 0x05: // 16-bit offset
                            write_u16(obj.data, off, static_cast<uint16_t>(target_offset & 0xFFFF));
                            break;
                        case 0x06: { // 16:32 pointer (32-bit offset + 16-bit selector)
                            const uint32_t ptr_off = target_obj.is_32bit()
                                                         ? (target_obj.load_base + target_offset)
                                                         : target_offset;
                            write_u32(obj.data, off, ptr_off);
                            write_u16(obj.data, off + 4, target_obj.selector);
                            break;
                        }
                        case 0x07: // 32-bit offset
                            write_u32(obj.data, off, target_obj.load_base + target_offset);
                            break;
                        default:
                            throw std::runtime_error("Unsupported LE fixup source type: " +
                                                     std::to_string(src_type));
                    }
                    img.relocations_applied++;
                };

                if (is_list) {
                    for (uint8_t k = 0; k < list_count; ++k) {
                        int16_t srcoff = read_i16(file, cur);
                        cur += 2;
                        apply_one(srcoff);
                    }
                } else {
                    apply_one(single_srcoff);
                }
            }
        }
    }

    return img;
}

} // namespace gp2
