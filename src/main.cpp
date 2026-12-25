#include "le_loader.hpp"
#include "vm.hpp"

#include <cstdio>
#include <exception>
#include <filesystem>

int main(int argc, char** argv) {
    try {
        std::filesystem::path game_dir =
            (argc > 1) ? std::filesystem::path(argv[1])
                       : std::filesystem::path("Grand-Prix-II_DOS_EN_v10b");

        std::filesystem::path exe_path = game_dir / "GP2.EXE";
        if (!std::filesystem::exists(exe_path)) {
            exe_path = game_dir / "gp2.exe";
        }
        if (!std::filesystem::exists(exe_path)) {
            std::fprintf(stderr, "Error: Could not find GP2.EXE in '%s'\n", game_dir.c_str());
            std::fprintf(stderr, "Usage: %s [path/to/gp2/directory]\n", argv[0]);
            return 1;
        }

        std::printf("[gp2forArm] Loading %s...\n", exe_path.c_str());
        gp2::LeImage image = gp2::load_le_executable(exe_path);

        std::printf("[LE] Header @ 0x%x | Pages: %u (%u B) | Relocations applied: %u\n",
                    image.le_header_offset, image.num_pages, image.page_size,
                    image.relocations_applied);
        for (const auto& obj : image.objects) {
            std::printf("  Obj %u: load=0x%08x (orig=0x%08x) size=0x%08x sel=0x%04x %s%s%s %s\n",
                        obj.index, obj.load_base, obj.orig_base, obj.virtual_size, obj.selector,
                        obj.is_readable() ? "R" : "-",
                        obj.is_writable() ? "W" : "-",
                        obj.is_executable() ? "X" : "-",
                        obj.is_32bit() ? "32-bit" : "16-bit");
        }
        std::printf("[LE] Entry: obj %u : 0x%08x -> 0x%08x\n",
                    image.eip_object, image.eip_offset, image.entry_eip());
        std::printf("[LE] Stack: obj %u : 0x%08x -> 0x%08x\n",
                    image.esp_object, image.esp_offset, image.initial_esp());

        gp2::VmConfig cfg;
        cfg.game_dir = game_dir;
        gp2::Gp2Vm vm(cfg);
        vm.load_image(image);
        vm.run();
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "[FATAL] %s\n", e.what());
        return 1;
    }
}
