# gp2forArm

A native macOS (Apple Silicon / ARM64) execution environment and modernization layer for Geoff Crammond's **Grand Prix 2 (1996)** — inspired by `x86GP2`.

> **Legal Notice:** This repository contains **no** copyrighted Grand Prix 2 assets or binaries. You must supply your own legal copy of Grand Prix 2 (`GP2.EXE` and original game data files).

---

## Goal & Architecture

Instead of emulating an entire legacy MS-DOS PC, `gp2forArm` runs the original 32-bit x86 game logic inside an embedded x86-32 JIT core and replaces the DOS/hardware layer with native macOS High-Level Emulation (HLE):

- **DOS/4GW LE Loader (`src/le_loader.*`)**: Walks the `MZ → BW → inner MZ → LE` chain in `GP2.EXE`, relocates all 3 LE objects above 1 MB (`0x00200000+`), and applies all 44,216 fixup relocations.
- **x86-32 CPU & Memory (`src/vm.*`)**: Runs original `GP2.EXE` machine code on Apple Silicon via **Unicorn Engine** (x86-32 JIT) with a flat protected-mode GDT, conventional/VGA memory layout (`0x00000000–0x000FFFFF`), PSP/environment block, and 32 MB extended RAM.
- **HLE Layer (In Progress)**: Intercepts DOS/4GW (`INT 21h`), DPMI (`INT 31h`), VGA/SVGA/VESA (`INT 10h` + DAC ports), keyboard/mouse/wheel input, timers, and audio, mapping them natively to macOS via **SDL2**.
- **Future Modernization**: Once the game boots and runs stably, specific engine routines can be hooked natively for widescreen rendering, unlocked frame rates, modern steering wheel/gamepad support, and community mod compatibility.

---

## Progress & Roadmap

### Milestone 1 — Project Setup, LE Loader & Unicorn Bootstrap ✅
- [x] C++20 / CMake build setup with Unicorn Engine & SDL2 (`arm64`)
- [x] Full DOS/4GW `LE` executable parser & relocator (`44,216` relocations applied cleanly)
- [x] Protected-mode GDT, PSP/environment setup, and 32 MB memory map
- [x] Verified smoke test: `GP2.EXE` boots Watcom C/C++32 startup (`_cstart_`) on Apple Silicon and reaches its first DOS call (`INT 21h AX=3000h`)

### Milestone 2 — DOS/4GW & DPMI High-Level Emulation 🚧 *(Next)*
- [ ] `INT 21h` DOS services (version, PSP/env, file I/O mapped to game directory, memory, date/time)
- [ ] `INT 31h` DPMI services (linear memory allocation, selector management, protected-mode interrupt vectors, real-mode interrupt simulation)
- [ ] Basic hardware/BIOS stubs (`INT 10h`, `INT 33h`, timer/BDA) to trace startup past initialization

### Milestone 3 — First Video Frame & Interactive Menus 📋
- [ ] SDL2 window + VGA/SVGA/VESA framebuffer presentation
- [ ] VGA DAC palette ports (`0x3C8`/`0x3C9`) and vertical retrace status (`0x3DA`)
- [ ] Keyboard, mouse (`INT 33h`), and PIT/timer (`INT 08h`) integration

### Milestone 4 — Audio, Controllers & x86GP2 Features 📋
- [ ] Audio subsystem (Sound Blaster / Miles/AIL HLE via SDL2 audio)
- [ ] Native macOS GameController / steering wheel & pedal support
- [ ] Engine hooks for higher frame rates, widescreen resolutions, and mod support

---

## Building on macOS (Apple Silicon)

### Dependencies
```bash
brew install cmake unicorn sdl2 pkg-config
```

### Build
```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

### Run
```bash
./build/gp2forArm /path/to/GrandPrix2
```
