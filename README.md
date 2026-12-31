# 📺 Full RGB TV & Video Mode Switcher for Wii U + vWii (Aroma)

[![WUPS](https://img.shields.io/badge/Platform-Wii%20U%20%28Aroma%29-blue.svg)](https://aroma.foryour.cafe/)
[![License: GPL v3](https://img.shields.io/badge/License-GPLv3-blue.svg)](LICENSE)
[![Release](https://img.shields.io/badge/Release-v1.0.0-green.svg)](https://github.com/Masana1/full-rgb-tv-wiiu/releases)

A native **WUPS plugin** for Nintendo Wii U (Aroma) that locks **true 24-bit Full Range RGB (0–255)** HDMI output at the hardware driver level in **Wii U mode** and provides a **dynamic on-the-fly video mode switcher** (integrating the extended modes from `wiiu-video-mode-changer`), paired with a companion **`evWii-mod`** plugin and **custom 68HC11 `OpenDMCUFirm` firmwares** bringing **true 24-bit Full RGB (0–255)** and **clean progressive 240p/288p** to **vWii mode**.

> **Project Status:** This release and its complete source code are published as-is for the Wii U homebrew community. Feel free to inspect, fork, or build upon it.

---

## 🌟 Overview & Technical Highlights

### 1. Wii U Mode — `Full.RGB.TV.wps`
By default, the Wii U forces HDMI video into **Limited Range RGB (16–235)** and resets it on title launches or menu transitions. `Full RGB TV` solves this cleanly at the driver level:

- **Hardware-Level Lock in `tve.rpl` & `avm.rpl`:** Neutralizes the write point for the master RGB variable (`DAT_10003B28`) and the 13 `avm.rpl` system calls that force limited range, preserving Full RGB (0–255) across soft reboots and game transitions.
- **Clean Handshake & Stability:** Eliminates forced 720p ⇄ 1080p resolution jumps, `VPADRead` hook dependency, abrupt `DCSetVIClock` PLL cutoffs, and unsynchronized writes during `ON_APPLICATION_ENDS`. Synchronizes with the HDMI transmitter via `AVMIsAVOutReady` and resolves symbols dynamically through `OSDynLoad_FindExport`.
- **On-the-Fly Video Mode Switcher (`wiiu-video-mode-changer` integration):** Switch resolutions and refresh rates directly from the Aroma overlay without leaving your game or entering Wii U System Settings:
  - **Composite / Analog:** 480i (NTSC 60Hz), 576i (PAL 50Hz), 480i PAL60 (60Hz)
  - **HDMI Standard:** 480p (60Hz), 576p (50Hz), 720p (50Hz & 60Hz), 1080i (50Hz & 60Hz), 1080p (50Hz & 60Hz)
  - **HDMI 3D:** 720p 3D Frame Packing
- **vWii HDMI Unlock:** Enables clean 24-bit RGB HDMI output for vWii mode when paired with `evWii-mod`.

### 2. vWii Mode — `evwii-mod.wps` & Custom `OpenDMCUFirm` (68HC11) Firmwares
In vWii mode, the Wii U's display microcontroller (**DMCU**, 68HC11 architecture) controls the video pipeline and normally restricts HDMI output to YCbCr 4:2:2 / limited range while force-deinterlacing 240p/288p content as 480i/576i.

This release includes **custom-built `OpenDMCUFirm` firmwares** bundled directly inside **`evWii-mod`** (`v1.0-mod`, a fork of GaryOderNichts' `evWii`):

- **Custom Full RGB 24-bit DMCU Firmware (`dmcu_fullrgb.d.hex`):**
  - Configures the HDMI/DVOA output pipeline for true **24-bit Full RGB (0–255)**.
  - Applies a **TV-only (bank 0) 256-entry pre-stretch LUT** (`DC_LUT_30_COLOR`, `0x1923`) combined with a **BT.601 YCbCr→RGB Color Space Conversion (CSC) matrix** encoded in two's complement (`0x18E0`–`0x18EC`, `D1GRPH_CSC_ENABLE` `0x1850`) to recover full 0–255 dynamic range without crushed blacks or color shifts.
  - **Automatic Mode Detection (`gVwiiFullRGB`):** Automatically detects whether `Full RGB TV` enabled RGB HDMI output or left stock YCbCr, adapting cleanly without breaking stock setups.
- **Custom Progressive 240p / 288p DMCU Firmware (`dmcu_240p.d.hex`):**
  - Detects 240p/288p vWii signals and **bypasses the forced 480i/576i deinterlacer** (disabling Kernel + MAD deinterlacing and removing the interlace frame offset).
  - Applies **exact CRTC genlock timings** for clean, progressive line-doubled/scaled HDMI output (480p / 720p / 1080p), with automatic bypass in `1080i` (`OP_MODE_1080I`).
- **Unified Full RGB + 240p DMCU Firmware (`dmcu_fullrgb_240p.d.hex`):**
  - Combines both pipelines into a single DMCU firmware image within the 68HC11 memory constraints — set as the default in `evWii-mod`.

---

## 📥 Installation (Aroma)

1. Download **`Full.RGB.TV.wps`** and **`evwii-mod.wps`** from the [Releases](https://github.com/Masana1/full-rgb-tv-wiiu/releases) page.
2. **Important (vWii):** If you already have the original `evWii.wps` installed, **delete it** before adding `evwii-mod.wps`. Do not run both plugins at the same time.
3. Copy both `.wps` files to your SD card at:
   ```text
   sd:/wiiu/environments/aroma/plugins/
   ```
4. Ensure `WiiUPluginLoaderBackend` is present in:
   ```text
   sd:/wiiu/environments/aroma/modules/
   ```
5. Set your TV/monitor HDMI input range to **Full RGB** (or **Auto**), then boot into Aroma.

---

## 🎮 Usage

Open the WUPS Config Menu at any time by pressing **`L + D-Pad Down + Minus (-)`** on the GamePad, Wii U Pro Controller, or Classic Controller.

### 1. `Full RGB TV`
- **Full RGB Mode:** Choose between **Disabled** (Limited 16–235), **Enabled (Session only)**, or **Enabled (Apply on Boot)** persisted across coldboots via the WUPS Storage API.
- **Video Mode / Resolution:** Switch resolutions and refresh rates on the fly without leaving your game.

### 2. `evWii-mod` (`General → DMCU Source`)
Available DMCU firmware options in order:
1. **`OpenDMCU (Full RGB + 240p)`** *(default)* — 24-bit Full RGB + clean progressive 240p/288p (`dmcu_fullrgb_240p.d.hex`).
2. **`OpenDMCU (Full RGB)`** — 24-bit Full RGB only (`dmcu_fullrgb.d.hex`).
3. **`OpenDMCU (240p)`** — Clean progressive 240p/288p only (`dmcu_240p.d.hex`).
4. **`OpenDMCU (Default)`** — Standard `OpenDMCUFirm` (`dmcu.d.hex`, use with stock YCbCr in vWii).
5. **`Stock`** — Official Wii U DMCU firmware (use with stock YCbCr in vWii).
6. **`SD Card`** — Loads a custom firmware from `sd:/wiiu/dmcu.d.hex`.

---

## 🖥️ CRT & Compatibility Notes

- **HDMI Only for Full RGB:** Full RGB (0–255) applies strictly to the HDMI output.
- **CRT Compatibility:** The `240p` / `Full RGB + 240p` DMCU firmwares are **vWii-only** and do **not** output native 15kHz 240p over the analog AV Multi-Out port (Composite / RGB SCART / Component). They prevent vWii from deinterlacing 240p/288p as 480i/576i and output clean progressive video over **HDMI (480p / 720p / 1080p)**:
  - **31kHz VGA PC CRT** (via HDMI-to-VGA adapter) or **HDMI-to-240p downscaler** (GBS-C, RetroTINK, etc.): works great.
  - **Standard 15kHz SD CRT** via analog AV cables: the Wii U still outputs 480i/576i.
  - **1080i Output:** 240p genlock adjustments are bypassed in 1080i mode.
- **Other Display Plugins:** Plugins that require unmodified CSC registers (`D1GRPH_CSC_ENABLE == 0`) may refuse to apply matrix-based color filters while Full RGB CSC is active.

---

## 🛠️ Building from Source

### 1. Building `Full RGB TV` & `evWii-mod`
**Prerequisites:** `devkitPPC`, `wut`, `wups`, `libmocha`

```bash
# Build standard release
make

# Build debug release (Full RGB TV, UDP logging on port 4405)
make DEBUG=1

# Clean build directory
make clean
```

Or with Docker (`Full RGB TV`):
```bash
docker build . -t full-rgb-tv-builder
docker run -it --rm -v ${PWD}:/project full-rgb-tv-builder make
```

### 2. Building the Custom `OpenDMCUFirm` (68HC11) Firmwares
Using `garyodernichts/dmcubuilder`:
```bash
docker run --rm -v "${PWD}:/project" garyodernichts/dmcubuilder make CUSTOM=1 PREFIX="wine /gnu-68hc1x/app/bin/m6811-elf-" SUFFIX=".exe"
```
Place the four compiled firmwares (`dmcu.d.hex`, `dmcu_240p.d.hex`, `dmcu_fullrgb.d.hex`, `dmcu_fullrgb_240p.d.hex`) in `evWii-mod/data/` before building `evwii-mod.wps`.

### Formatting Code via Docker
```bash
docker run --rm -v ${PWD}:/src ghcr.io/wiiu-env/clang-format:13.0.0-2 -r ./src -i
```

---

## 🙏 Special Thanks & Acknowledgments

- **Google Gemini:** AI pairing assistant for low-level reverse engineering, 68HC11 DMCU & PowerPC troubleshooting, code refactoring, and documentation.
- **[GaryOderNichts](https://github.com/GaryOderNichts):** For the original [`evWii`](https://github.com/GaryOderNichts/evWii) and [`OpenDMCUFirm`](https://github.com/GaryOderNichts/OpenDMCUFirm) projects that made the vWii Full RGB and 240p/288p DMCU firmwares possible.
- **[Lynx64](https://github.com/Lynx64) & [FIX94](https://github.com/FIX94):** For their work on [`wiiu-video-mode-changer`](https://github.com/Lynx64/wiiu-video-mode-changer) and video mode switching routines.
- **[Aroma Team](https://aroma.foryour.cafe/):** For the Aroma custom firmware environment.
- **[Maschell](https://github.com/Maschell) & [wiiu-env](https://github.com/wiiu-env):** For the Wii U Plugin System (WUPS) framework and devkit tools.
- **[devkitPro](https://devkitpro.org/):** For maintaining the devkitPPC and WUT toolchains.
- **The Wii U Homebrew Community:** For continuous support, hardware testing, and feedback.

---

## 📜 License

- **`Full RGB TV`** is licensed under the **GNU General Public License v3.0 (GPLv3)**. See the [LICENSE](LICENSE) file for details.
- **`evWii-mod`** and the custom **`OpenDMCUFirm`** firmwares are derivative works of GaryOderNichts' projects and are licensed under **GPLv2**.
