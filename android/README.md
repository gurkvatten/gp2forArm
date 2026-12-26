# gp2forArm — Android ARM64 Port (RG Rotate & Handhelds)

Native `arm64-v8a` Android port of `gp2forArm` sharing the exact same C++20 core (`src/`) as the macOS Apple Silicon version, tailored for D-pad + shoulder-button handhelds like the **RG Rotate**.

## Controls (RG Rotate / D-Pad Handhelds)

### In Race
| Button | Action |
| --- | --- |
| **D-Pad Left / Right** | Steer left / right (drives animated MOMO wheel & 3D front tyres) |
| **R1 / R2** | Accelerate |
| **L1 / L2** | Brake |
| **A** | Shift up (`Space`) |
| **B** | Back / `Esc` |
| **X** | Cycle camera (`V`) |
| **Start** | Pause (`P`) |

### In Menus
| Button | Action |
| --- | --- |
| **D-Pad** | Smooth virtual mouse cursor |
| **A** | Left mouse click |
| **B** | Right mouse click |
| **Start** | `Enter` |
| **Touchscreen** | Direct tap/drag mouse cursor |

### Handheld Hotkeys (Hold **Select**)
| Combo | Action |
| --- | --- |
| **Select + R1** | Cycle Retina upscaler (`Sharp 2x` → `xBRZ 2x` → `CAS 2x` → `CRT` → `Linear` → `Nearest`) |
| **Select + L1** | Cycle Hor+ aspect ratio (`4:3` → `16:10` → `16:9` → `Fill`) |
| **Select + Y** | Toggle animated MOMO wheel & 3D cockpit front tyres |
| **Select + X** | Toggle 60 Hz temporal frame blending |
| **Select + Start** | `Esc` |

## Installing GP2 Files on Your Handheld
1. Install `gp2forArm-android-arm64.apk` (from GitHub Actions Artifacts or Releases).
2. Launch **gp2forArm** once — it will automatically create the folder and display the exact path on screen, usually:
   ```text
   /Android/data/com.gurkvatten.gp2forArm/files/gp2/
   ```
   (or `/sdcard/gp2forArm/gp2/`).
3. Copy your legal Grand Prix 2 files (`GP2.EXE`, `BITMAPS/`, `CIRCUITS/`, `GAMEJAMS/`, `SOUND/`, `F1SYSTEM.DAT`, `F1GSTATE.SAV`) into that folder and relaunch!

## Building Locally (with Android SDK & NDK)
```bash
cd android
./fetch_sdl_java.sh
gradle assembleRelease
# Output APK: android/app/build/outputs/apk/release/app-release.apk
```
