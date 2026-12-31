# 📺 Full RGB TV & Video Mode Switcher for Wii U + vWii (Aroma)

[![WUPS](https://img.shields.io/badge/Platform-Wii%20U%20%28Aroma%29-blue.svg)](https://aroma.foryour.cafe/)
[![License: GPL v3](https://img.shields.io/badge/License-GPLv3-blue.svg)](LICENSE)
[![Release](https://img.shields.io/badge/Release-v1.0.0-green.svg)](https://github.com/Masana1/full-rgb-tv-wiiu/releases)

A native **WUPS plugin** for Nintendo Wii U (Aroma) that forces **true 24-bit Full Range RGB (0–255)** color output over HDMI on **Wii U and vWii**, paired with a **dynamic on-the-fly video mode switcher** and a companion **`evWii-mod`** plugin for **vWii Full RGB & clean progressive 240p/288p**.

> **Project Status:** This release and source code are published as-is for the community. Feel free to fork, study, or build on top of it.

---

## 🌟 Overview & Why This Plugin?

- **Native Full RGB (0–255) on Wii U:** By default, the Wii U outputs HDMI video in **Limited Range RGB (16–235)**. On modern PC monitors, OLED screens, HDMI capture cards, and TVs expecting Full RGB, this causes washed-out blacks and inaccurate color tracking. This plugin locks **Full RGB (0–255)** directly at the hardware driver level (`tve.rpl` / `avm.rpl`) across game launches and menu transitions without resolution jumps or black-screen freezes.
- **Full RGB (0–255) & Progressive 240p/288p on vWii:** Paired with the bundled **`evwii-mod.wps`** (a fork of `evWii` with custom `OpenDMCUFirm` firmwares), vWii gains true **24-bit Full RGB** over HDMI and **clean progressive 240p/288p** (disabling forced 480i/576i deinterlacing with genlock timings).
- **Quick Video Switching & Extended Modes:** Change video output resolutions and refresh rates directly through the Aroma menu without entering Wii U System Settings, including **720p 3D Frame Packing**, 50Hz/60Hz modes, and legacy analog modes (Composite & SCART PAL60).

---

## ✨ Features

- 🎨 **Full RGB Color Range (0–255):** Deep blacks and accurate color reproduction on both Wii U and vWii over HDMI.
- 🕹️ **vWii Progressive 240p / 288p (`evwii-mod.wps`):** Clean line-doubled/scaled progressive output for 240p/288p vWii games over HDMI.
- ⚡ **Fast Menu Switching:** Adjust color range and display modes directly from the Aroma overlay.
- 💾 **Persistence on Boot:** Saves your configuration across coldboots via the WUPS Storage API.
- 🔒 **Hardware-Level Stability:** Dynamic export resolution (`OSDynLoad_FindExport`), hardware lock in `tve.rpl`, and clean Aroma lifecycle handling (no resolution jumps or soft-reboot resets).
- 📺 **Extended Video Modes Supported:**
  - **Composite / Analog:** 480i (NTSC 60Hz), 576i (PAL 50Hz), 480i PAL60 (60Hz)
  - **HDMI Standard:** 480p (60Hz), 576p (50Hz), 720p (50Hz & 60Hz), 1080i (50Hz & 60Hz), 1080p (50Hz & 60Hz)
  - **HDMI 3D:** 720p 3D Frame Packing

---

## 📥 Installation (Aroma)

1. Download **`Full.RGB.TV.wps`** (and **`evwii-mod.wps`** for vWii Full RGB / 240p) from the [Releases](https://github.com/Masana1/full-rgb-tv-wiiu/releases) page.
2. **Important (vWii):** If you already have the original `evWii.wps` installed, **delete it** before installing `evwii-mod.wps`. Do not run both at the same time.
3. Copy the `.wps` file(s) to your SD card at:
   ```text
   sd:/wiiu/environments/aroma/plugins/
   ```
4. Make sure `WiiUPluginLoaderBackend` is present in:
   ```text
   sd:/wiiu/environments/aroma/modules/
   ```
5. Set your TV/monitor HDMI input range to **Full RGB** (or **Auto**), then boot into Aroma.

---

## 🎮 Usage

Open the WUPS Config Menu at any time by pressing **`L + D-Pad Down + Minus (-)`** on the GamePad, Wii U Pro Controller, or Classic Controller.

### 1. `Full RGB TV`
- **Full RGB Mode:** Enable **Full RGB (0–255)** for Wii U (and vWii HDMI output).
- **Video Mode / Resolution:** Choose your target resolution and refresh rate.

### 2. `evWii-mod` (`General → DMCU Source`)
Available DMCU firmware modes in order:
1. **`OpenDMCU (Full RGB + 240p)`** *(default)* — 24-bit Full RGB + clean progressive 240p/288p. Auto-detects RGB or stock YCbCr.
2. **`OpenDMCU (Full RGB)`** — 24-bit Full RGB only (standard vWii 240p handling).
3. **`OpenDMCU (240p)`** — Clean progressive 240p/288p only (standard YCbCr).
4. **`OpenDMCU (Default)`** — Standard `OpenDMCUFirm` (use with stock YCbCr in vWii).
5. **`Stock`** — Official Wii U DMCU firmware (use with stock YCbCr in vWii).
6. **`SD Card`** — Loads a custom firmware from `sd:/wiiu/dmcu.d.hex`.

---

## 🖥️ CRT & Compatibility Notes

- **HDMI Only for Full RGB:** Full RGB (0–255) applies to the HDMI output only.
- **CRT Compatibility:** The `240p` / `Full RGB + 240p` DMCU firmwares do **not** output native 15kHz 240p over the analog AV Multi-Out port. They prevent vWii from deinterlacing 240p/288p as 480i/576i and output clean progressive video over **HDMI (480p / 720p / 1080p)**:
  - **31kHz VGA PC CRT** (via HDMI-to-VGA adapter) or **HDMI-to-240p downscaler** (GBS-C, RetroTINK, etc.): works great.
  - **Standard 15kHz SD CRT** via analog AV cables: the Wii U still outputs 480i/576i.
  - **1080i Output:** 240p genlock adjustments are bypassed in 1080i mode.
- **Other Display Plugins:** Plugins that require unmodified CSC registers (`D1GRPH_CSC_ENABLE == 0`) may refuse to apply matrix-based color filters while Full RGB CSC is active.

---

## 🛠️ Building from Source

### Prerequisites
- **devkitPPC**
- **WUT**
- **WUPS**
- **libmocha**

### Compilation (`Full RGB TV`)
```bash
# Build standard release
make

# Build debug release (with UDP logging on port 4405)
make DEBUG=1

# Clean build directory
make clean
```

### Building with Docker
```bash
# 1. Build the docker container
docker build . -t full-rgb-tv-builder

# 2. Compile
docker run -it --rm -v ${PWD}:/project full-rgb-tv-builder make
```

### Formatting Code via Docker
```bash
docker run --rm -v ${PWD}:/src ghcr.io/wiiu-env/clang-format:13.0.0-2 -r ./src -i
```

---

## 🙏 Special Thanks & Acknowledgments

- **[GaryOderNichts](https://github.com/GaryOderNichts):** For the original [`evWii`](https://github.com/GaryOderNichts/evWii) and [`OpenDMCUFirm`](https://github.com/GaryOderNichts/OpenDMCUFirm) projects.
- **[Lynx64](https://github.com/Lynx64) & [FIX94](https://github.com/FIX94):** For their work on [`wiiu-video-mode-changer`](https://github.com/Lynx64/wiiu-video-mode-changer) and video mode switching routines.
- **[Aroma Team](https://aroma.foryour.cafe/):** For the Aroma custom firmware environment.
- **[Maschell](https://github.com/Maschell) & [wiiu-env](https://github.com/wiiu-env):** For the Wii U Plugin System (WUPS) framework and devkit tools.
- **[devkitPro](https://devkitpro.org/):** For maintaining the devkitPPC and WUT toolchains.
- **Google Gemini:** AI pairing assistant for troubleshooting, code refactoring, and documentation.
- **The Wii U Homebrew Community:** For continuous support, testing, and feedback.

---

## 📜 License

- **`Full RGB TV`** is licensed under the **GNU General Public License v3.0 (GPLv3)**. See the [LICENSE](LICENSE) file for details.
- **`evWii-mod`** and custom **`OpenDMCUFirm`** firmwares are based on GaryOderNichts' work and licensed under **GPLv2**.
