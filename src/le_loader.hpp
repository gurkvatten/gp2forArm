#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace gp2 {

struct LeObject {
    uint32_t index = 0;         // 1-based object index in LE
    uint32_t virtual_size = 0;
    uint32_t orig_base = 0;     // Linker default base from LE header
    uint32_t load_base = 0;     // Actual virtual address where we load it
    uint32_t flags = 0;
    uint32_t page_index = 0;    // 1-based first page index
    uint32_t page_count = 0;
    uint16_t selector = 0;      // GDT selector assigned to this object
    std::vector<uint8_t> data;  // Loaded & relocated bytes (size == virtual_size)

    bool is_readable() const { return (flags & 0x0001) != 0; }
    bool is_writable() const { return (flags & 0x0002) != 0; }
    bool is_executable() const { return (flags & 0x0004) != 0; }
    bool is_32bit() const { return (flags & 0x2000) != 0; }
};

struct LeImage {
    uint32_t le_header_offset = 0;
    uint32_t page_size = 0;
    uint32_t last_page_size = 0;
    uint32_t num_pages = 0;

    uint32_t eip_object = 0;    // 1-based
    uint32_t eip_offset = 0;
    uint32_t esp_object = 0;    // 1-based
    uint32_t esp_offset = 0;

    uint32_t entry_eip() const;
    uint32_t initial_esp() const;

    std::vector<LeObject> objects;
    uint32_t relocations_applied = 0;
};

struct LeLoadOptions {
    uint32_t base_address = 0x00200000; // Relocate above 1 MB conventional/VGA space
    uint32_t object_align = 0x00010000; // 64 KB alignment between objects
    uint16_t code32_selector = 0x0008;
    uint16_t data32_selector = 0x0010;
    uint16_t code16_selector = 0x0018;
};

// Loads a DOS/4GW Linear Executable (LE) from disk, maps its objects, and applies fixups.
LeImage load_le_executable(const std::filesystem::path& exe_path,
                           const LeLoadOptions& opts = {});

} // namespace gp2
