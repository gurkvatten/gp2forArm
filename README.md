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

### Milestone 2 — DOS/4GW & DPMI High-Level Emulation ✅
- [x] `INT 21h` DOS services (version, DOS/4GW check, PSP/env, case-insensitive file I/O mapped to game directory, FindFirst/FindNext, date/time, stdin status)
- [x] `INT 31h` DPMI services (linear memory allocation, conventional DOS memory pool, GDT selector management, protected-mode interrupt vectors, `AX=0300h` real-mode interrupt simulation)
- [x] Hardware/BIOS stubs (`INT 10h` VGA & VESA VBE 2.0 `4F00h–4F05h`, `INT 11h`/`12h`/`16h`/`1Ah`/`2Fh`/`33h`, BDA, VGA retrace port `0x3DA`, and periodic `INT 08h` timer IRQ injection)
- [x] Verified boot: `GP2.EXE` passes initialization, loads `f1system.dat`, `sound\sound.cfg`, `sound\hmidrv.386`, `sound/sample.cat`, `f1gstate.sav`, and `bitmaps\f1pcsvga.bin`, enters VESA 640×480×8 (`0x0101`), and renders pixels to video memory

### Milestone 3 — First Video Frame, Interactive Menus & Playable 3D Race ✅
- [x] SDL2 window + banked VESA 640×480×8 (`0x0101`) & VGA Mode 13h (`0x0013`) framebuffer presentation
- [x] VGA DAC palette ports (`0x3C7`/`0x3C8`/`0x3C9`) and `INT 10h AX=1010h/1012h` palette updates
- [x] Mouse HLE (`INT 33h AX=000Ch` protected-mode far callback + relative capture with `Cmd+G`/`F12`), keyboard HLE (`INT 15h AH=4Fh` bitmask + `INT 16h`), and PC gameport (`0x0201`) idle state
- [x] Verified end-to-end playable menus and 3D driving on track on Apple Silicon

### Milestone 4 — Multithreaded Performance, Sound Blaster Audio & Controllers ✅
- [x] Dedicated CPU/Audio/PIT thread + double-buffered macOS main SDL2/Metal render thread (~148 MIPS in Release `-O3`)
- [x] Accurate 8253/8254 PIT Channel 0 (`0x40`/`0x43`) timer pacing
- [x] Phase-locked Sound Blaster Pro/16 DSP (`0x220–0x22F`) + 8-bit DMA Channel 1 + IRQ 7 (`INT 0x0F`) wired to SDL2 stereo audio (lag-free engine & race SFX)
- [x] Native macOS GameController support via SDL2 mapped to PC Gameport (`0x0201`) with hotplug

### Milestone 5 — x86GP2 Modernization & Polish ✅
- [x] Fullscreen toggle (`Cmd+F` / `F11`) and configurable pixel/linear scaling
- [x] Configuration file (`gp2forArm.cfg`, see [gp2forArm.cfg.example](gp2forArm.cfg.example)) for GP2 path, window size, fullscreen, aspect mode, frame blending, scaling, and audio
- [x] Widescreen display modes (`4:3`, `16:10`, `16:9`, `Fill`) with live `F9` toggle
- [x] Optional 60 Hz temporal frame blending (`F8` live toggle) + live GP2 FPS & mode status in the window title

### Milestone 6 — True Hor+ Widescreen, Full-Speed TCG Chaining, macOS `.app` & CI ✅
- [x] True **Hor+ 3D Widescreen** (`16:10` / `16:9`): dynamically patches GP2's 3D horizontal projection constant (`Obj3 + 0xA6E4` / `0xA6EC`) while keeping vertical FOV unchanged, giving 1:1 car geometry with wider field of view live via `F9`
- [x] **Performance overhaul:** 3D-race full-speed QEMU TCG block chaining (`count = 0` with STI-safe `UC_HOOK_CODE` yields & 64 MB JIT cache), zero-copy `uc_mem_map_ptr` VGA/Audio RAM, `O(1)` double-buffer swap, and full **PIT Channel 2 (`0x42`/`0x43`/`0x61`)** emulation for accurate Processor Occupancy — hitting **22–25 FPS** in SVGA 640×480!
- [x] Clickable macOS **`gp2forArm.app`** bundle (`build/app/gp2forArm.app`) with native macOS folder picker on first launch (auto-saves to `~/Library/Application Support/gp2forArm/gp2forArm.cfg`)
- [x] GitHub Actions CI workflow (`.github/workflows/build-macos.yml`) building and verifying `arm64` Release CLI & `.app` on `macos-15`

### Milestone 7 — Mod Overlay, Modern Controls & Zero-Copy Extended RAM ✅
- [x] **Non-destructive mod overlay (`mod_dir`):** Configure `mod_dir` in `gp2forArm.cfg` (or `--mod-dir <path>`) to load community carsets, tracks, and sound packs without modifying your vanilla GP2 files
- [x] **Modern driving controls:** Configurable keyboard profiles (`controls = classic | arrows | wasd` or `--controls`) plus gamepad/steering wheel `steering_deadzone` and `steering_sensitivity` tuning
- [x] **Zero-copy 32 MB extended RAM (`uc_mem_map_ptr`):** Direct page-aligned host RAM backing for both conventional and extended memory

### Milestone 8 — x86GP2-Style Animated Wheel & Real 3D Cockpit Front Tyres (`F7`) ✅
- [x] **Real 3D cockpit front tyres (`GP2.EXE` 3D engine hook):** Enables GP2's built-in own-car 3D cockpit rendering (`Obj3 + 0x18EE4` + `Obj1 + 0x28598` Cam 0 visibility mask) so your car's actual 3D spinning & steering front wheels render natively behind the cockpit mirrors and nose cowling
- [x] **Animated `MOMO` steering wheel:** Precisely masks and smoothly rotates the live-rendered `MOMO` wheel rim and T-spoke at 60 Hz in response to keyboard (`classic`/`arrows`/`wasd`) or gamepad/wheel steering, preserving the LCD display and LED rev lights untouched
- [x] **Palette-independent auto-detection & live toggle:** Automatically activates only in SVGA 640×480 cockpit view across all teams/mods (stays off in menus and TV cameras), configurable via `animated_cockpit = true` in `gp2forArm.cfg` or toggled live with `F7`
- [x] **DOS file-save & pause-menu fixes:** Added `INT 21h` `AH=41h` (Delete), `56h` (Rename), `6Ch` (Extended Open/Create) + write flushing so GP2 saves `F1GSTATE.SAV` reliably on `Main Menu → Exit`, and added debounce around `P`/`Esc` for stable pause menus

### Milestone 9 — Retina HD Upscaling Suite (`F6`) ✅
- [x] **6 live-switchable upscaler modes (`F6`):** `Sharp 2x` (Sharp-Bilinear 1280×960, 0.21 ms), `xBRZ 2x` (edge-directed 2× anti-aliasing for 3D polygons & text, 1.40 ms), `CAS 2x` (Contrast-Adaptive Sharpening, 1.76 ms), `CRT` (1996 SVGA scanlines + phosphor glow, 0.15 ms), `Linear`, and `Nearest`
- [x] **Zero CPU-thread impact:** Runs entirely on the macOS render thread with per-mode `SDL_SetTextureScaleMode` and configurable default via `upscaler = sharp | xbrz | cas | crt | linear | nearest` in `gp2forArm.cfg` (or `--upscaler <mode>`)

---

## Controls & Hotkeys

| Shortcut | Action |
| --- | --- |
| Click window | Capture mouse for GP2 menus |
| `Cmd+G` / `F12` | Release / toggle mouse capture |
| `Cmd+F` / `F11` | Toggle borderless desktop fullscreen |
| `F9` | Cycle Hor+ aspect ratio (`4:3` → `16:10` → `16:9` → `Fill`) |
| `F8` | Toggle 60 Hz temporal frame blending |
| `F7` | Toggle x86GP2-style animated steering wheel & 3D front tyres |
| `F6` | Cycle Retina HD upscaler (`Sharp 2x` → `xBRZ 2x` → `CAS 2x` → `CRT` → `Linear` → `Nearest`) |
| `Cmd+Q` | Quit `gp2forArm` |

---

## Download (Prebuilt Release)

1. Download `gp2forArm-v*-macos-arm64.zip` from the [GitHub Releases](https://github.com/gurkvatten/gp2forArm/releases) page and unzip it.
2. Since the `.app` is ad-hoc signed, clear the macOS Gatekeeper quarantine attribute once:
   ```bash
   xattr -cr gp2forArm.app
   ```
3. Double-click `gp2forArm.app` and select your Grand Prix 2 folder (containing `GP2.EXE`).

---

## Building on macOS (Apple Silicon)

### Dependencies
```bash
brew install cmake unicorn sdl2 pkg-config
```

### Build
```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
```

### Run
* **Clickable macOS App:** Open `build/app/gp2forArm.app` (prompts for your Grand Prix 2 folder on first launch).
* **Terminal CLI:**
```bash
./build/gp2forArm /path/to/GrandPrix2
```
