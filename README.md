# gp2forArm

A native macOS (Apple Silicon / ARM64) execution environment and modernization layer for Geoff Crammond's **Grand Prix 2 (1996)** — inspired by `x86GP2`.

> **Legal Notice:** This repository contains **no** copyrighted Grand Prix 2 assets or binaries. You must supply your own legal copy of Grand Prix 2 (`GP2.EXE` and game data files).

## Architecture

`gp2forArm` uses an **embedded x86-32 CPU core (Unicorn Engine) + High-Level Emulation (HLE)** approach:

- **LE Loader (`src/le_loader.*`)**: Parses the DOS/4GW Linear Executable (`LE`) embedded in `GP2.EXE`, loads its 32-bit/16-bit objects above 1 MB, and applies all LE fixup relocations.
- **CPU & Memory (`src/vm.*`)**: Runs original `GP2.EXE` machine code on Apple Silicon via Unicorn Engine (x86-32 JIT) with a flat protected-mode GDT and conventional/VGA memory layout.
- **HLE Layer (WIP)**: Intercepts DOS/4GW (`INT 21h`), DPMI (`INT 31h`), VGA/VESA (`INT 10h` + DAC ports), input, timers, and audio, mapping them natively to macOS via SDL2.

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
