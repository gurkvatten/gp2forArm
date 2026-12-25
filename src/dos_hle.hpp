#pragma once

#include "dpmi_hle.hpp"
#include "input.hpp"
#include "video.hpp"

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>
#include <unicorn/unicorn.h>

namespace gp2 {

class DosHle {
public:
    DosHle(uc_engine* uc, DpmiHle& dpmi, VideoSystem& video, InputSystem& input,
           std::filesystem::path game_dir, std::filesystem::path mod_dir, uint16_t psp_selector);
    ~DosHle();

    // Protected-mode software interrupts
    bool handle_int21();
    bool handle_int10();
    bool handle_int16();
    bool handle_int1a();
    bool handle_int2f();
    bool handle_int33();

    // Real-mode simulated interrupt (invoked via DPMI INT 31h AX=0300h)
    bool handle_rm_int(uint8_t intno, DpmiRmcs& rmcs);

    bool exited() const { return exited_; }
    uint8_t exit_code() const { return exit_code_; }
    bool in_race() const { return in_race_; }

private:
    std::filesystem::path resolve_in_root(const std::filesystem::path& root,
                                          const std::string& dos_path) const;
    std::filesystem::path resolve_dos_path(const std::string& dos_path,
                                           bool for_write = false) const;

    struct FindState {
        std::vector<std::filesystem::directory_entry> entries;
        size_t index = 0;
        std::string pattern;
    };

    uc_engine* uc_ = nullptr;
    DpmiHle& dpmi_;
    VideoSystem& video_;
    InputSystem& input_;
    std::filesystem::path game_dir_;
    std::filesystem::path mod_dir_;
    uint16_t psp_selector_ = 0;

    std::unordered_map<uint16_t, std::FILE*> files_;
    uint16_t next_fd_ = 5; // 0=stdin, 1=stdout, 2=stderr, 3=aux, 4=prn

    uint32_t dta_addr_ = 0x00010080; // Default DTA is PSP:0080h
    FindState find_state_;

    uint8_t current_drive_ = 2; // C:
    std::string current_dir_;   // Relative to game_dir_ (empty = root)

    bool exited_ = false;
    uint8_t exit_code_ = 0;
    bool in_race_ = false;
};

} // namespace gp2
