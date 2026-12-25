#include "dos_hle.hpp"
#include "hle_common.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>

namespace gp2 {

namespace {

std::string to_lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

bool wildcard_match(const std::string& pattern, const std::string& text) {
    const std::string p = to_lower(pattern);
    const std::string t = to_lower(text);
    size_t pi = 0, ti = 0, star = std::string::npos, match = 0;
    while (ti < t.size()) {
        if (pi < p.size() && (p[pi] == '?' || p[pi] == t[ti])) {
            ++pi;
            ++ti;
        } else if (pi < p.size() && p[pi] == '*') {
            star = pi++;
            match = ti;
        } else if (star != std::string::npos) {
            pi = star + 1;
            ti = ++match;
        } else {
            return false;
        }
    }
    while (pi < p.size() && p[pi] == '*') ++pi;
    return pi == p.size();
}

} // namespace

DosHle::DosHle(uc_engine* uc, DpmiHle& dpmi, std::filesystem::path game_dir, uint16_t psp_selector)
    : uc_(uc),
      dpmi_(dpmi),
      game_dir_(std::move(game_dir)),
      psp_selector_(psp_selector) {}

DosHle::~DosHle() {
    for (auto& [fd, fp] : files_) {
        if (fp) std::fclose(fp);
    }
}

std::filesystem::path DosHle::resolve_dos_path(const std::string& dos_path) const {
    std::string p = dos_path;
    // Strip drive prefix (e.g. "C:")
    if (p.size() >= 2 && p[1] == ':') {
        p = p.substr(2);
    }
    // Convert backslashes to slashes
    std::replace(p.begin(), p.end(), '\\', '/');

    // Strip leading slashes or "/GP2/" virtual root
    while (!p.empty() && p.front() == '/') p.erase(p.begin());
    if (to_lower(p).rfind("gp2/", 0) == 0) {
        p = p.substr(4);
    }

    std::filesystem::path cur = game_dir_;
    if (!current_dir_.empty() && dos_path.find(':') == std::string::npos &&
        (dos_path.empty() || (dos_path[0] != '\\' && dos_path[0] != '/'))) {
        cur /= current_dir_;
    }

    // Resolve each component case-insensitively
    size_t start = 0;
    while (start < p.size()) {
        size_t slash = p.find('/', start);
        std::string comp = (slash == std::string::npos) ? p.substr(start) : p.substr(start, slash - start);
        start = (slash == std::string::npos) ? p.size() : slash + 1;
        if (comp.empty() || comp == ".") continue;
        if (comp == "..") {
            if (cur != game_dir_) cur = cur.parent_path();
            continue;
        }

        std::filesystem::path direct = cur / comp;
        if (std::filesystem::exists(direct)) {
            cur = direct;
            continue;
        }
        bool matched = false;
        if (std::filesystem::is_directory(cur)) {
            const std::string target = to_lower(comp);
            for (const auto& entry : std::filesystem::directory_iterator(cur)) {
                if (to_lower(entry.path().filename().string()) == target) {
                    cur = entry.path();
                    matched = true;
                    break;
                }
            }
        }
        if (!matched) {
            cur = direct;
        }
    }
    return cur;
}

bool DosHle::handle_int21() {
    const uint32_t eax = reg_read32(uc_, UC_X86_REG_EAX);
    const uint8_t ah = static_cast<uint8_t>((eax >> 8) & 0xFF);
    const uint8_t al = static_cast<uint8_t>(eax & 0xFF);
    const uint16_t bx = reg_read16(uc_, UC_X86_REG_EBX);
    const uint32_t ecx = reg_read32(uc_, UC_X86_REG_ECX);
    const uint32_t edx = reg_read32(uc_, UC_X86_REG_EDX);
    const uint16_t ds = reg_read16(uc_, UC_X86_REG_DS);
    const uint32_t ds_base = dpmi_.selector_base(ds);

    switch (ah) {
        case 0x02: { // Write character to stdout (DL)
            std::putchar(static_cast<int>(edx & 0xFF));
            std::fflush(stdout);
            set_al(uc_, static_cast<uint8_t>(edx & 0xFF));
            return true;
        }
        case 0x09: { // Write '$'-terminated string at DS:EDX
            std::string s;
            for (uint32_t i = 0; i < 4096; ++i) {
                uint8_t c = mem_read8(uc_, ds_base + edx + i);
                if (c == '$') break;
                s.push_back(static_cast<char>(c));
            }
            std::printf("[DOS PRINT] %s", s.c_str());
            std::fflush(stdout);
            set_al(uc_, '$');
            return true;
        }
        case 0x0B: { // Check standard input status (AL=00h no char, FFh char available)
            set_al(uc_, 0x00);
            return true;
        }
        case 0x0E: { // Select default drive (DL)
            current_drive_ = static_cast<uint8_t>(edx & 0xFF);
            set_al(uc_, 26); // Number of logical drives
            return true;
        }
        case 0x19: { // Get current default drive
            set_al(uc_, current_drive_);
            return true;
        }
        case 0x1A: { // Set DTA address (DS:EDX)
            dta_addr_ = ds_base + edx;
            return true;
        }
        case 0x25: { // Set interrupt vector (AL = intno, DS:EDX = handler)
            dpmi_.set_pm_vector(al, ds, edx);
            return true;
        }
        case 0x2A: { // Get system date
            std::time_t now = std::time(nullptr);
            std::tm tm{};
            localtime_r(&now, &tm);
            set_cx(uc_, static_cast<uint16_t>(tm.tm_year + 1900));
            set_dx(uc_, static_cast<uint16_t>(((tm.tm_mon + 1) << 8) | tm.tm_mday));
            set_al(uc_, static_cast<uint8_t>(tm.tm_wday));
            return true;
        }
        case 0x2C: { // Get system time
            std::time_t now = std::time(nullptr);
            std::tm tm{};
            localtime_r(&now, &tm);
            set_cx(uc_, static_cast<uint16_t>((tm.tm_hour << 8) | tm.tm_min));
            set_dx(uc_, static_cast<uint16_t>((tm.tm_sec << 8) | 0));
            return true;
        }
        case 0x2F: { // Get DTA address -> ES:EBX
            reg_write32(uc_, UC_X86_REG_ES, 0x0010);
            reg_write32(uc_, UC_X86_REG_EBX, dta_addr_);
            return true;
        }
        case 0x30: { // Get DOS Version (MS-DOS 5.00; clear EBX so Watcom doesn't detect Phar Lap)
            reg_write32(uc_, UC_X86_REG_EAX, 0x00000005u); // AL=5 (major), AH=0 (minor)
            reg_write32(uc_, UC_X86_REG_EBX, 0x00000000u);
            reg_write32(uc_, UC_X86_REG_ECX, 0x00000000u);
            set_cf(uc_, false);
            return true;
        }
        case 0x33: { // Extended break check (AL=00 get, AL=01 set)
            if (al == 0x00) {
                set_dx(uc_, 0);
            }
            set_cf(uc_, false);
            return true;
        }
        case 0x35: { // Get interrupt vector (AL = intno -> ES:EBX)
            PmVector vec = dpmi_.get_pm_vector(al);
            reg_write32(uc_, UC_X86_REG_ES, vec.selector);
            reg_write32(uc_, UC_X86_REG_EBX, vec.offset);
            return true;
        }
        case 0x3B: { // Change current directory (DS:EDX)
            std::string dir = mem_read_cstr(uc_, ds_base + edx);
            std::printf("[DOS CHDIR] '%s'\n", dir.c_str());
            set_cf(uc_, false);
            return true;
        }
        case 0x3C: { // Create or truncate file (DS:EDX = path, CX = attr)
            std::string dos_path = mem_read_cstr(uc_, ds_base + edx);
            std::filesystem::path host_path = resolve_dos_path(dos_path);
            std::FILE* fp = std::fopen(host_path.c_str(), "w+b");
            if (!fp) {
                std::printf("[DOS CREATE FAIL] '%s' -> '%s'\n", dos_path.c_str(), host_path.c_str());
                set_ax(uc_, 0x0003); // Path not found
                set_cf(uc_, true);
                return true;
            }
            uint16_t fd = next_fd_++;
            files_[fd] = fp;
            std::printf("[DOS CREATE] '%s' -> fd=%u\n", dos_path.c_str(), fd);
            set_ax(uc_, fd);
            set_cf(uc_, false);
            return true;
        }
        case 0x3D: { // Open existing file (DS:EDX = path, AL = access mode)
            std::string dos_path = mem_read_cstr(uc_, ds_base + edx);
            std::filesystem::path host_path = resolve_dos_path(dos_path);
            const uint8_t mode_bits = al & 0x03;
            const char* fmode = (mode_bits == 0) ? "rb" : "r+b";
            std::FILE* fp = std::fopen(host_path.c_str(), fmode);
            if (!fp && mode_bits != 0) {
                fp = std::fopen(host_path.c_str(), "rb");
            }
            if (!fp) {
                std::printf("[DOS OPEN FAIL] '%s' (mode=%u)\n", dos_path.c_str(), mode_bits);
                set_ax(uc_, 0x0002); // File not found
                set_cf(uc_, true);
                return true;
            }
            uint16_t fd = next_fd_++;
            files_[fd] = fp;
            std::printf("[DOS OPEN] '%s' -> fd=%u\n", dos_path.c_str(), fd);
            set_ax(uc_, fd);
            set_cf(uc_, false);
            return true;
        }
        case 0x3E: { // Close file (BX = handle)
            auto it = files_.find(bx);
            if (it != files_.end()) {
                if (it->second) std::fclose(it->second);
                files_.erase(it);
                set_cf(uc_, false);
            } else if (bx < 5) {
                set_cf(uc_, false);
            } else {
                set_ax(uc_, 0x0006); // Invalid handle
                set_cf(uc_, true);
            }
            return true;
        }
        case 0x3F: { // Read from file (BX = handle, ECX = count, DS:EDX = buf)
            auto it = files_.find(bx);
            if (it == files_.end() || !it->second) {
                set_ax(uc_, 0x0006);
                set_cf(uc_, true);
                return true;
            }
            std::vector<uint8_t> buf(ecx);
            size_t n = std::fread(buf.data(), 1, ecx, it->second);
            if (n > 0) {
                uc_mem_write(uc_, ds_base + edx, buf.data(), n);
            }
            reg_write32(uc_, UC_X86_REG_EAX, static_cast<uint32_t>(n));
            set_cf(uc_, false);
            return true;
        }
        case 0x40: { // Write to file (BX = handle, ECX = count, DS:EDX = buf)
            std::vector<uint8_t> buf(ecx);
            if (ecx > 0) {
                uc_mem_read(uc_, ds_base + edx, buf.data(), ecx);
            }
            if (bx == 1 || bx == 2) {
                std::fwrite(buf.data(), 1, ecx, (bx == 1) ? stdout : stderr);
                std::fflush((bx == 1) ? stdout : stderr);
                reg_write32(uc_, UC_X86_REG_EAX, ecx);
                set_cf(uc_, false);
                return true;
            }
            auto it = files_.find(bx);
            if (it == files_.end() || !it->second) {
                set_ax(uc_, 0x0006);
                set_cf(uc_, true);
                return true;
            }
            size_t n = std::fwrite(buf.data(), 1, ecx, it->second);
            reg_write32(uc_, UC_X86_REG_EAX, static_cast<uint32_t>(n));
            set_cf(uc_, false);
            return true;
        }
        case 0x42: { // LSEEK (BX = handle, CX:DX = signed offset, AL = origin)
            auto it = files_.find(bx);
            if (it == files_.end() || !it->second) {
                set_ax(uc_, 0x0006);
                set_cf(uc_, true);
                return true;
            }
            const int32_t offset = static_cast<int32_t>((static_cast<uint32_t>(ecx & 0xFFFF) << 16) |
                                                        (edx & 0xFFFF));
            int whence = SEEK_SET;
            if (al == 1) whence = SEEK_CUR;
            else if (al == 2) whence = SEEK_END;
            if (std::fseek(it->second, offset, whence) != 0) {
                set_ax(uc_, 0x0019);
                set_cf(uc_, true);
                return true;
            }
            long pos = std::ftell(it->second);
            set_dx(uc_, static_cast<uint16_t>((static_cast<uint32_t>(pos) >> 16) & 0xFFFF));
            set_ax(uc_, static_cast<uint16_t>(static_cast<uint32_t>(pos) & 0xFFFF));
            set_cf(uc_, false);
            return true;
        }
        case 0x43: { // Get/Set file attributes (AL=0 get, DS:EDX = path)
            std::string dos_path = mem_read_cstr(uc_, ds_base + edx);
            std::filesystem::path host_path = resolve_dos_path(dos_path);
            if (!std::filesystem::exists(host_path)) {
                set_ax(uc_, 0x0002);
                set_cf(uc_, true);
                return true;
            }
            if (al == 0) {
                uint16_t attr = std::filesystem::is_directory(host_path) ? 0x0010 : 0x0020;
                set_cx(uc_, attr);
            }
            set_cf(uc_, false);
            return true;
        }
        case 0x44: { // IOCTL
            if (al == 0x00) { // Get device info (BX = handle)
                if (bx <= 2) {
                    set_dx(uc_, 0x0080 | (bx == 0 ? 0x01 : 0x02)); // Character device (stdin/stdout)
                } else {
                    set_dx(uc_, 0x0002); // Regular disk file on drive C:
                }
                set_cf(uc_, false);
                return true;
            }
            set_cf(uc_, false);
            return true;
        }
        case 0x47: { // Get current directory (DL = drive, DS:ESI = 64-byte buffer)
            const uint32_t esi = reg_read32(uc_, UC_X86_REG_ESI);
            const std::string dir = current_dir_.empty() ? "GP2" : ("GP2\\" + current_dir_);
            uc_mem_write(uc_, ds_base + esi, dir.c_str(), dir.size() + 1);
            set_cf(uc_, false);
            return true;
        }
        case 0x4C: { // Terminate with return code (AL)
            exited_ = true;
            exit_code_ = al;
            std::printf("[DOS EXIT] Program exited with code %u\n", al);
            uc_emu_stop(uc_);
            return true;
        }
        case 0x4E: // FindFirst (DS:EDX = pattern, CX = attr)
        case 0x4F: { // FindNext
            if (ah == 0x4E) {
                std::string pat = mem_read_cstr(uc_, ds_base + edx);
                std::replace(pat.begin(), pat.end(), '\\', '/');
                std::filesystem::path dir_path = game_dir_;
                std::string file_pat = pat;
                size_t last_slash = pat.rfind('/');
                if (last_slash != std::string::npos) {
                    dir_path = resolve_dos_path(pat.substr(0, last_slash));
                    file_pat = pat.substr(last_slash + 1);
                }
                find_state_.entries.clear();
                find_state_.index = 0;
                find_state_.pattern = file_pat;
                if (std::filesystem::is_directory(dir_path)) {
                    for (const auto& entry : std::filesystem::directory_iterator(dir_path)) {
                        if (wildcard_match(file_pat, entry.path().filename().string())) {
                            find_state_.entries.push_back(entry);
                        }
                    }
                }
            }
            if (find_state_.index >= find_state_.entries.size()) {
                set_ax(uc_, 0x0012); // No more files
                set_cf(uc_, true);
                return true;
            }
            const auto& entry = find_state_.entries[find_state_.index++];
            uint8_t dta[43]{};
            dta[21] = entry.is_directory() ? 0x10 : 0x20;
            uint32_t fsize = entry.is_regular_file() ? static_cast<uint32_t>(entry.file_size()) : 0;
            dta[26] = static_cast<uint8_t>(fsize & 0xFF);
            dta[27] = static_cast<uint8_t>((fsize >> 8) & 0xFF);
            dta[28] = static_cast<uint8_t>((fsize >> 16) & 0xFF);
            dta[29] = static_cast<uint8_t>((fsize >> 24) & 0xFF);
            std::string fname = entry.path().filename().string();
            std::transform(fname.begin(), fname.end(), fname.begin(),
                           [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
            std::strncpy(reinterpret_cast<char*>(dta + 30), fname.c_str(), 12);
            dta[42] = 0;
            uc_mem_write(uc_, dta_addr_, dta, sizeof(dta));
            set_cf(uc_, false);
            return true;
        }
        case 0x51: // Get current PSP selector
        case 0x62: {
            set_bx(uc_, psp_selector_);
            set_cf(uc_, false);
            return true;
        }
        case 0xFF: { // DOS/4GW installation check (AX=FF00h, DX=0078h)
            if (al == 0x00 && (edx & 0xFFFF) == 0x0078) {
                reg_write32(uc_, UC_X86_REG_EAX, 0x4734FFFFu);
                reg_write32(uc_, UC_X86_REG_GS, 0x0010);
                set_cf(uc_, false);
                return true;
            }
            set_cf(uc_, true);
            return true;
        }
        default:
            std::printf("[DOS] Unhandled INT 21h AH=0x%02x AL=0x%02x EBX=0x%08x ECX=0x%08x EDX=0x%08x\n",
                        ah, al, reg_read32(uc_, UC_X86_REG_EBX), ecx, edx);
            set_cf(uc_, true);
            return false;
    }
}

bool DosHle::handle_int10() {
    const uint16_t ax = reg_read16(uc_, UC_X86_REG_EAX);
    const uint8_t ah = static_cast<uint8_t>((ax >> 8) & 0xFF);
    const uint8_t al = static_cast<uint8_t>(ax & 0xFF);
    const uint16_t bx = reg_read16(uc_, UC_X86_REG_EBX);
    const uint16_t dx = reg_read16(uc_, UC_X86_REG_EDX);

    if (ah == 0x00) { // Set video mode
        video_mode_ = al & 0x7F;
        vesa_mode_ = video_mode_;
        std::printf("[VGA] Set video mode 0x%02x\n", video_mode_);
        return true;
    }
    if (ah == 0x0F) { // Get current video mode
        set_ax(uc_, static_cast<uint16_t>((80 << 8) | video_mode_));
        set_bx(uc_, 0);
        return true;
    }
    if (ah == 0x10 && (al == 0x02 || al == 0x12 || al == 0x10)) {
        // Set EGA/VGA palette registers / DAC color block (handled in Milestone 3)
        return true;
    }
    if (ah == 0x1A && al == 0x00) { // Get display combination code -> VGA color
        set_ax(uc_, 0x001A);
        set_bx(uc_, 0x0008);
        return true;
    }
    if (ax == 0x4F02) { // VESA Set SuperVGA Video Mode
        vesa_mode_ = bx & 0x7FFF;
        vesa_bank_ = 0;
        std::printf("[VESA] Set VBE mode 0x%04x\n", vesa_mode_);
        set_ax(uc_, 0x004F);
        return true;
    }
    if (ax == 0x4F03) { // VESA Get Current Video Mode
        set_bx(uc_, vesa_mode_);
        set_ax(uc_, 0x004F);
        return true;
    }
    if (ax == 0x4F05) { // VESA CPU Video Memory Window Control (bank switch)
        if ((bx >> 8) == 0) {
            vesa_bank_ = dx;
        } else {
            set_dx(uc_, vesa_bank_);
        }
        set_ax(uc_, 0x004F);
        return true;
    }
    std::printf("[VGA] Unhandled INT 10h AX=0x%04x BX=0x%04x\n", ax, bx);
    return true;
}

bool DosHle::handle_int16() {
    const uint8_t ah = static_cast<uint8_t>((reg_read32(uc_, UC_X86_REG_EAX) >> 8) & 0xFF);
    if (ah == 0x01 || ah == 0x11) { // Check keystroke -> ZF=1 (no key)
        uint32_t eflags = reg_read32(uc_, UC_X86_REG_EFLAGS);
        eflags |= (1u << 6); // ZF=1
        reg_write32(uc_, UC_X86_REG_EFLAGS, eflags);
        return true;
    }
    if (ah == 0x02 || ah == 0x12) { // Get shift flags
        set_al(uc_, 0);
        return true;
    }
    std::printf("[KBD] Unhandled INT 16h AH=0x%02x\n", ah);
    return true;
}

bool DosHle::handle_int1a() {
    const uint8_t ah = static_cast<uint8_t>((reg_read32(uc_, UC_X86_REG_EAX) >> 8) & 0xFF);
    if (ah == 0x00) { // Read system clock ticks (~18.2 Hz)
        auto now = std::chrono::steady_clock::now().time_since_epoch();
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now).count();
        uint32_t ticks = static_cast<uint32_t>((ms * 182) / 10000);
        set_cx(uc_, static_cast<uint16_t>((ticks >> 16) & 0xFFFF));
        set_dx(uc_, static_cast<uint16_t>(ticks & 0xFFFF));
        set_al(uc_, 0);
        return true;
    }
    return true;
}

bool DosHle::handle_int2f() {
    const uint16_t ax = reg_read16(uc_, UC_X86_REG_EAX);
    // Stub: report not installed (AL=0) for most multiplex checks (MSCDEX, etc.)
    std::printf("[INT 2Fh] Multiplex AX=0x%04x (stubbed)\n", ax);
    return true;
}

bool DosHle::handle_int33() {
    const uint16_t ax = reg_read16(uc_, UC_X86_REG_EAX);
    if (ax == 0x0000) { // Reset mouse -> installed, 2 buttons
        set_ax(uc_, 0xFFFF);
        set_bx(uc_, 0x0002);
        return true;
    }
    if (ax == 0x0003) { // Get mouse position & buttons
        set_bx(uc_, 0);
        set_cx(uc_, 320);
        set_dx(uc_, 200);
        return true;
    }
    return true;
}

bool DosHle::handle_rm_int(uint8_t intno, DpmiRmcs& rmcs) {
    const uint16_t ax = static_cast<uint16_t>(rmcs.eax & 0xFFFF);
    const uint8_t ah = static_cast<uint8_t>((ax >> 8) & 0xFF);

    if (intno == 0x10) {
        if (ah == 0x00) {
            video_mode_ = static_cast<uint8_t>(ax & 0x7F);
            std::printf("[RM VGA] Set video mode 0x%02x\n", video_mode_);
            rmcs.flags &= ~1u;
            return true;
        }
        if (ah == 0x0F) {
            rmcs.eax = (rmcs.eax & 0xFFFF0000u) | (80u << 8) | video_mode_;
            rmcs.ebx &= 0xFFFF0000u;
            rmcs.flags &= ~1u;
            return true;
        }
        if (ax == 0x1A00) {
            rmcs.eax = (rmcs.eax & 0xFFFF0000u) | 0x001A;
            rmcs.ebx = (rmcs.ebx & 0xFFFF0000u) | 0x0008;
            rmcs.flags &= ~1u;
            return true;
        }
        if (ax == 0x4F00) { // VESA: Return VBE Controller Information -> ES:DI
            const uint32_t buf = (static_cast<uint32_t>(rmcs.es) << 4) + (rmcs.edi & 0xFFFF);
            uint8_t vbe[256]{};
            std::memcpy(vbe, "VESA", 4);
            vbe[4] = 0x00; vbe[5] = 0x02; // VBE 2.0
            // Mode list right inside buffer at +0x80: 0x101 (640x480x8), 0x100 (640x400x8), 0xFFFF
            const uint16_t list_off = static_cast<uint16_t>((rmcs.edi & 0xFFFF) + 0x80);
            vbe[14] = static_cast<uint8_t>(list_off & 0xFF);
            vbe[15] = static_cast<uint8_t>((list_off >> 8) & 0xFF);
            vbe[16] = static_cast<uint8_t>(rmcs.es & 0xFF);
            vbe[17] = static_cast<uint8_t>((rmcs.es >> 8) & 0xFF);
            vbe[18] = 64; vbe[19] = 0; // 4 MB (64 * 64KB)
            vbe[0x80] = 0x01; vbe[0x81] = 0x01; // Mode 0x101 (640x480x256)
            vbe[0x82] = 0x00; vbe[0x83] = 0x01; // Mode 0x100 (640x400x256)
            vbe[0x84] = 0xFF; vbe[0x85] = 0xFF; // End of mode list
            uc_mem_write(uc_, buf, vbe, sizeof(vbe));
            rmcs.eax = (rmcs.eax & 0xFFFF0000u) | 0x004F;
            rmcs.flags &= ~1u;
            std::printf("[RM VESA] 4F00h Get VBE Info -> VBE 2.0 (640x480x8)\n");
            return true;
        }
        if (ax == 0x4F01) { // VESA: Return VBE Mode Info (CX = mode, ES:DI = 256B buf)
            const uint16_t mode = static_cast<uint16_t>(rmcs.ecx & 0xFFFF);
            const uint32_t buf = (static_cast<uint32_t>(rmcs.es) << 4) + (rmcs.edi & 0xFFFF);
            uint8_t mi[256]{};
            // Attributes: supported + color + graphics + LFB
            mi[0] = 0x9B; mi[1] = 0x00;
            mi[2] = 0x07; // WinA: relocatable, readable, writable
            mi[4] = 64; mi[5] = 0; // Granularity 64 KB
            mi[6] = 64; mi[7] = 0; // Window size 64 KB
            mi[8] = 0x00; mi[9] = 0xA0; // WinA seg 0xA000
            uint16_t w = 640, h = (mode == 0x100) ? 400 : 480;
            mi[16] = static_cast<uint8_t>(w & 0xFF); mi[17] = static_cast<uint8_t>(w >> 8); // BytesPerScanLine
            mi[18] = static_cast<uint8_t>(w & 0xFF); mi[19] = static_cast<uint8_t>(w >> 8); // XResolution
            mi[20] = static_cast<uint8_t>(h & 0xFF); mi[21] = static_cast<uint8_t>(h >> 8); // YResolution
            mi[22] = 8; mi[23] = 16; // Char cell
            mi[24] = 1; // Planes
            mi[25] = 8; // BPP
            mi[26] = 1; // Banks
            mi[27] = 4; // Packed pixel
            // PhysBasePtr at +40: 0xE0000000 (linear framebuffer)
            mi[40] = 0x00; mi[41] = 0x00; mi[42] = 0x00; mi[43] = 0xE0;
            uc_mem_write(uc_, buf, mi, sizeof(mi));
            rmcs.eax = (rmcs.eax & 0xFFFF0000u) | 0x004F;
            rmcs.flags &= ~1u;
            std::printf("[RM VESA] 4F01h Mode 0x%04x -> %ux%ux8 LFB=0xE0000000\n", mode, w, h);
            return true;
        }
        if (ax == 0x4F02) { // VESA: Set VBE Mode (BX = mode)
            const uint16_t mode = static_cast<uint16_t>(rmcs.ebx & 0xFFFF);
            std::printf("[RM VESA] 4F02h Set VBE Mode 0x%04x\n", mode);
            rmcs.eax = (rmcs.eax & 0xFFFF0000u) | 0x004F;
            rmcs.flags &= ~1u;
            return true;
        }
    }

    if (intno == 0x11) { // Equipment list (VGA + FPU + floppy)
        rmcs.eax = (rmcs.eax & 0xFFFF0000u) | 0x0023;
        rmcs.flags &= ~1u;
        return true;
    }

    if (intno == 0x33) {
        if (ax == 0x0000) {
            rmcs.eax = (rmcs.eax & 0xFFFF0000u) | 0xFFFF;
            rmcs.ebx = (rmcs.ebx & 0xFFFF0000u) | 0x0002;
            rmcs.flags &= ~1u;
            return true;
        }
        rmcs.flags &= ~1u;
        return true;
    }

    if (intno == 0x2F) {
        // MSCDEX / multiplex: pretend CD-ROM not present or return cleanly
        rmcs.flags &= ~1u;
        return true;
    }

    return false;
}

} // namespace gp2
