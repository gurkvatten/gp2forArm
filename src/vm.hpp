#pragma once

#include "le_loader.hpp"

#include <cstdint>
#include <filesystem>
#include <unicorn/unicorn.h>

namespace gp2 {

struct VmConfig {
    std::filesystem::path game_dir;
    uint64_t max_instructions = 1000000;
    bool trace_io = true;
};

class Gp2Vm {
public:
    explicit Gp2Vm(VmConfig config);
    ~Gp2Vm();

    Gp2Vm(const Gp2Vm&) = delete;
    Gp2Vm& operator=(const Gp2Vm&) = delete;

    void load_image(const LeImage& image);
    void run();
    void dump_registers() const;

private:
    void setup_memory_and_gdt(const LeImage& image);
    void setup_psp_and_env();
    void write_gdt_entry(uint16_t index, uint32_t base, uint32_t limit,
                         uint8_t access, uint8_t flags);

    static void on_interrupt(uc_engine* uc, uint32_t intno, void* user_data);
    static uint32_t on_port_in(uc_engine* uc, uint32_t port, int size, void* user_data);
    static void on_port_out(uc_engine* uc, uint32_t port, int size, uint32_t value, void* user_data);
    static bool on_unmapped_mem(uc_engine* uc, uc_mem_type type, uint64_t address,
                                int size, int64_t value, void* user_data);

    static constexpr uint32_t kConvMemBase   = 0x00000000;
    static constexpr uint32_t kConvMemSize   = 0x00100000; // 1 MB
    static constexpr uint32_t kPspAddr       = 0x00010000;
    static constexpr uint32_t kEnvAddr       = 0x00011000;
    static constexpr uint32_t kGdtAddr       = 0x00100000;
    static constexpr uint32_t kGdtSize       = 0x00010000; // 64 KB
    static constexpr uint32_t kExtMemBase    = 0x00200000;
    static constexpr uint32_t kExtMemSize    = 0x02000000; // 32 MB

    static constexpr uint16_t kSelCode32     = 0x0008;
    static constexpr uint16_t kSelData32     = 0x0010;
    static constexpr uint16_t kSelCode16     = 0x0018;
    static constexpr uint16_t kSelPsp        = 0x0020;
    static constexpr uint16_t kSelEnv        = 0x0028;

    VmConfig config_;
    uc_engine* uc_ = nullptr;
    uint32_t entry_eip_ = 0;
    uint32_t initial_esp_ = 0;
    uint64_t interrupt_count_ = 0;
};

} // namespace gp2
