#include <avm/tv.h>
#include <coreinit/cache.h>
#include <coreinit/dynload.h>
#include <coreinit/memory.h>
#include <coreinit/memorymap.h>
#include <coreinit/mutex.h>
#include <coreinit/thread.h>
#include <coreinit/time.h>
#include <coreinit/title.h>
#include <malloc.h>
#include <atomic>
#include <cinttypes>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <utility>
#include <wups.h>
#include <wups/config/WUPSConfigCategory.h>
#include <wups/config/WUPSConfigItemMultipleValues.h>
#include <wups/config_api.h>
#include <wups/storage.h>

#ifdef DEBUG
#include <whb/log.h>
#include <whb/log_udp.h>
#define LOG_INIT()   WHBLogUdpInit()
#define LOG_DEINIT() WHBLogUdpDeinit()
#define LOG_I(fmt, ...)                                                                        \
    do {                                                                                       \
        OSTime _now  = OSGetTime();                                                            \
        uint32_t _ms = static_cast<uint32_t>(OSTicksToMilliseconds(_now));                     \
        WHBLogPrintf("[FullRGB][%ums] " fmt "\n", _ms, ##__VA_ARGS__);                         \
    } while (0)
#else
#define LOG_INIT()      do { } while (0)
#define LOG_DEINIT()    do { } while (0)
#define LOG_I(fmt, ...) do { } while (0)
#endif

WUPS_PLUGIN_NAME("Full RGB TV & WiiU Video Mode");
WUPS_PLUGIN_DESCRIPTION("True Hardware Full RGB (0-255) for Wii U + vWii + Video Mode Changer");
WUPS_PLUGIN_VERSION("v1.0.0");
WUPS_PLUGIN_AUTHOR("Masana, Lynx64, FIX94");
WUPS_PLUGIN_LICENSE("GPLv3");

WUPS_USE_STORAGE("Full_RGB_TV");

#ifndef WUPS_STORAGE_ROOT_ITEM
#define WUPS_STORAGE_ROOT_ITEM ((wups_storage_item) 0)
#endif

#define AUTOBOOT_STABILIZATION_DELAY_MS 6000u
#define AUTOBOOT_STACK_SIZE             0x8000u
#define GX2_TV_TILE_MODE_2D_TILED_THIN1 4u

// Verified static Ghidra addresses in tve.rpl (.text @ 0x02000000)
#define GHIDRA_TVE_FUN_02000F58       0x02000F58u // lis r4, hi(DAT_1000402C)
#define GHIDRA_TVE_FUN_02000F60       0x02000F60u // lwz r4, lo(DAT_1000402C)(r4)
#define GHIDRA_TVE_FORCE_RGB_IMPL     0x020165FCu // FUN_020165fc (TVESetForceRGBMode body)

// FUN_02016614 (.text):
//   - Wii U HD (colorMode=2, 0x020166B4): outFmt 4 -> 5 => in=5(0x8), out=5(0x8) => C2 = 0x88 (Full->Full 1:1)
//   - vWii HD  (colorMode=0/1):           inFmt -> 5(0x8), outFmt -> 5(0x8)      => C2 = 0x88 (Full->Full 1:1)
//   - SD branch (0x020166CC..0x020166E8): reads req->wiiCompat at 0x0C(r3) set by FUN_02016dd8:
//       * Wii U SD (0x0C(r3) == 0): inFmt=0 (0x0), outFmt=5 (0x8) => C2 = 0x08 (YCbCr BT.601 -> Full RGB 0-255)
//       * vWii SD  (0x0C(r3) == 1): inFmt=0 (0x0), outFmt=5 (0x8) => C2 = 0x08 (Full RGB) or C2 = 0x00 (Stock)
#define GHIDRA_TVE_6614_VWII_HD_IN    0x02016668u // li r11, 1 -> li r11, 5 (inFmt=5 -> C2_In=0x8)
#define GHIDRA_TVE_6614_HD0_BNE       0x02016674u // bne 0x020166f0 -> b 0x020166f0
#define GHIDRA_TVE_6614_HD1_BNE       0x02016698u // bne 0x020166f0 -> b 0x020166f0
#define GHIDRA_TVE_6614_WIIU_HD_OUT   0x020166B4u // li r12, 4 -> li r12, 5 (outFmt=5 -> C2_Out=0x8 => C2=0x88 Wii U)
#define GHIDRA_TVE_6614_SD_LOAD       0x020166CCu // lwz r12, lo(ForceRGB)(r11) -> lwz r12, 0x0c(r3)
#define GHIDRA_TVE_6614_SD_BNE        0x020166DCu // bne 0x020166f0 -> stw r0, 0x18(r3)
#define GHIDRA_TVE_6614_SD_SLOT1      0x020166E0u // stw r12, 0x14(r3) -> li r11, 5 (Full) / bne 0x020166e8 (Stock)
#define GHIDRA_TVE_6614_SD_SLOT2      0x020166E4u // li r11, 0 -> li r0, 5
#define GHIDRA_TVE_6614_SD_SLOT3      0x020166E8u // stw r11, 0x18(r3) -> stw r0, 0x14(r3)
#define GHIDRA_TVE_6614_VWII_HD_OUT   0x020166F0u // li r10, 4 -> li r10, 5 (outFmt=5 -> C2_Out=0x8 => C2=0x88 vWii HD)

// FUN_020167a4 (.text): persistent AVI InfoFrame PB1=RGB + PB3 Full Range (Q1:Q0=10)
#define GHIDRA_TVE_AVI_PB1_LOAD0      0x0201681Cu // lwz r7, lo(ForceRGB)(r9) -> lwz r7, 0x0c(r3) (WiiU Full + vWii Stock)
#define GHIDRA_TVE_AVI_PB1_BNE0       0x02016824u // bne 0x0201685c -> b 0x0201685c (Full) / beq 0x0201685c (vWii Stock)
#define GHIDRA_TVE_AVI_PB1_BNE1       0x02016844u // bne 0x0201685c -> b 0x0201685c
#define GHIDRA_TVE_AVI_PB3_SD         0x020168E4u // li r8, 0x00 -> li r8, 0x08
#define GHIDRA_TVE_AVI_PB3_HD         0x02016944u // li r8, 0x10 -> li r8, 0x18

// MN864718 0x00:0x05: 24-bit RGB input (b4=0, b3=0 => 0xA0) vs stock 16-bit YCbCr (b4=1, b3=1 => 0xB8)
#define GHIDRA_TVE_WIICOMPAT_REG05_63    0x0200B6F4u // oris r8, r8, 0x3800 <-> 0x2000
#define GHIDRA_TVE_WIICOMPAT_REG05_67_B4 0x0200B750u // ori r5, r7, 0x10 (0x60E50010) <-> rlwinm r5, r7, 0, 28, 26 (0x54E50734)
#define GHIDRA_TVE_WIICOMPAT_REG05_67_B3 0x0200B764u // li r11, 1 (0x39600001) <-> li r11, 0 (0x39600000)

// Verified static Ghidra addresses in dc.rpl (.text @ 0x02000000)
// FUN_0200c0b8 (called by DCCompat): clears DVOA_ENABLE (0x1C20) bit 8 in vWii HD Full RGB mode
// so dmcu.d.hex auto-detects Full RGB 24-bit (bit 8 = 0) vs Stock / SD 16-bit YCbCr (bit 8 = 1).
// DVOB_ENABLE (GamePad) is always kept at bit 8 = 1 by DVO_SetEnable() in dmcu.d.hex.
#define GHIDRA_DC_COMPAT_IMPL         0x02001ED8u // DCCompat
#define GHIDRA_DC_COMPAT_DVOA_BIT8    0x0200C154u // ori r5, r3, 0x100 (0x60650100) -> rlwinm r5, r3, 0, 24, 22 (0x5465062C)

typedef int32_t (*AVMSetTVScanMode_t)(uint32_t mode, uint32_t colorMode, int32_t port);
typedef int32_t (*AVMSetTVTileMode_t)(uint8_t mode);
typedef int32_t (*AVMSetTVVideoRegion_t)(AVMTvVideoRegion region, TVEPort port, AVMTvResolution res);
typedef int32_t (*AVMSetTVOutPort_t)(TVEPort port, AVMTvResolution res);
typedef int32_t (*AVMSetTVScanResolution_t)(AVMTvResolution res);
typedef int32_t (*AVMSetTVAspectRatio_t)(AVMTvAspectRatio ratio);
typedef void (*AVMGetTVScanMode_t)(AVMTvResolution *res);
typedef int32_t (*AVMGetTVAspectRatio_t)(AVMTvAspectRatio *ratio);
typedef int32_t (*AVMDebugIsNTSC_t)(void);
typedef int32_t (*AVMIsAVOutReady_t)(void);
typedef TVEPort (*TVEGetCurrentPort_t)(void);
typedef int32_t (*TVESetForceRGBMode_t)(uint32_t mode);

// Aroma syscall 0x2500: KernelCopyData(dst_phys, src_phys, len)
extern "C" void SC0x25_KernelCopyData(uint32_t dstPhys, uint32_t srcPhys, uint32_t len);
asm(
    ".globl SC0x25_KernelCopyData\n"
    "SC0x25_KernelCopyData:\n"
    "li 0, 0x2500\n"
    "sc\n"
    "blr\n"
);

static inline uint32_t DirectRead32(uint32_t addr) {
    return *reinterpret_cast<const volatile uint32_t *>(addr);
}

static inline uint8_t DirectRead8(uint32_t addr) {
    return *reinterpret_cast<const volatile uint8_t *>(addr);
}

static uint32_t ResolveExportImpl(void *exportPtr) {
    uint32_t addr = reinterpret_cast<uint32_t>(exportPtr);
    if (!OSIsAddressValid(addr)) return 0;
    uint32_t op = DirectRead32(addr);
    if ((op >> 26) == 18) {
        int32_t rel = static_cast<int32_t>((op & 0x03FFFFFCu) << 6) >> 6;
        addr += rel;
    }
    return OSIsAddressValid(addr) ? addr : 0;
}

static uint32_t ResolvePPCAddr(uint32_t opHi, uint32_t opLo) {
    uint32_t hi = (opHi & 0xFFFFu) << 16;
    int16_t  lo = static_cast<int16_t>(opLo & 0xFFFFu);
    return static_cast<uint32_t>(static_cast<int32_t>(hi) + lo);
}

static bool WriteKernelSafe32(uint32_t effectiveAddr, uint32_t newValue) {
    if (!OSIsAddressValid(effectiveAddr)) return false;
    if (DirectRead32(effectiveAddr) == newValue) return true;

    uint32_t dstPhys = OSEffectiveToPhysical(effectiveAddr);
    if (!dstPhys) return false;

    alignas(32) uint32_t srcBuf[8] = {0};
    srcBuf[0] = newValue;
    DCFlushRange(srcBuf, sizeof(srcBuf));

    uint32_t srcPhys = OSEffectiveToPhysical(reinterpret_cast<uint32_t>(&srcBuf[0]));
    if (!srcPhys) return false;

    SC0x25_KernelCopyData(dstPhys, srcPhys, sizeof(uint32_t));

    void *aligned = reinterpret_cast<void *>(effectiveAddr & ~0x1Fu);
    DCFlushRange(aligned, 0x20);
    asm volatile("sync; isync;");
    ICInvalidateRange(aligned, 0x20);
    asm volatile("sync; isync;");

    return (DirectRead32(effectiveAddr) == newValue);
}

static void PatchInstructionPair(const char *label, uint32_t addr, uint32_t origOp, uint32_t patchOp, bool applyPatch) {
    (void) label;
    if (!OSIsAddressValid(addr)) return;
    uint32_t curOp    = DirectRead32(addr);
    uint32_t targetOp = applyPatch ? patchOp : origOp;
    if (curOp != origOp && curOp != patchOp) {
        LOG_I("Patch [%s] @ 0x%08X: unexpected opcode 0x%08X", label, addr, curOp);
        return;
    }
    if (curOp != targetOp) {
        bool ok = WriteKernelSafe32(addr, targetOp);
        (void) ok;
        LOG_I("Patch [%s] @ 0x%08X: 0x%08X -> 0x%08X (%s, read=0x%08X)",
              label, addr, curOp, targetOp, ok ? "OK" : "FAIL", DirectRead32(addr));
    }
}

static void PatchInstructionMulti(const char *label, uint32_t addr, uint32_t targetOp,
                                  const uint32_t *validOps, size_t validCount) {
    (void) label;
    if (!OSIsAddressValid(addr)) return;
    uint32_t curOp = DirectRead32(addr);
    bool     known = false;
    for (size_t i = 0; i < validCount; ++i) {
        if (curOp == validOps[i]) {
            known = true;
            break;
        }
    }
    if (!known) {
        LOG_I("Patch [%s] @ 0x%08X: unexpected opcode 0x%08X", label, addr, curOp);
        return;
    }
    if (curOp != targetOp) {
        bool ok = WriteKernelSafe32(addr, targetOp);
        (void) ok;
        LOG_I("Patch [%s] @ 0x%08X: 0x%08X -> 0x%08X (%s, read=0x%08X)",
              label, addr, curOp, targetOp, ok ? "OK" : "FAIL", DirectRead32(addr));
    }
}

enum ConfigOperatingMode : uint32_t { MODE_STANDARD = 0, MODE_VIDEO_MODE_CHANGER = 1 };
enum RGBStartupOptions : uint32_t { RGB_STARTUP_DISABLED = 0, RGB_STARTUP_ENABLED = 1 };
enum VwiiModeOptions : uint32_t { VWII_MODE_STOCK = 0, VWII_MODE_FULL_RGB = 1 };
enum AutobootRegInitOptions : uint32_t { AUTOBOOT_REGINIT_DISABLED = 0, AUTOBOOT_REGINIT_ENABLED = 1 };
enum StandardResList : uint32_t { STD_RES_480P = 0, STD_RES_720P = 1, STD_RES_1080I = 2, STD_RES_1080P = 3 };

static OSMutex  s_PatchMutex;
static uint32_t s_TVEDelta             = 0;
static uint32_t s_DCDelta              = 0;
static uint32_t s_TVEColorModeVarAddr  = 0; // DAT_100053e0
static uint32_t s_TVEStatePtrAddr      = 0; // DAT_1000402C
static uint32_t s_TVEForceRGBVarAddr   = 0; // DAT_10003b28
static std::atomic<bool>     s_ColdBootExecuted{false};
static std::atomic<bool>     s_ConfigMenuOpen{false};
static std::atomic<bool>     s_InApplyVideoSettings{false};
static std::atomic<uint32_t> s_AppGen{0};

static uint32_t s_SelectedStdRes          = STD_RES_1080P;
static uint32_t s_SelectedRGB             = RGB_STARTUP_ENABLED;
static uint32_t s_SelectedVwiiMode        = VWII_MODE_FULL_RGB;
static uint32_t s_SelectedConfigMode      = MODE_STANDARD;
static uint32_t s_SelectedAutobootRegInit = AUTOBOOT_REGINIT_ENABLED;
static uint32_t s_SelectedAdvRegion       = 1;
static uint32_t s_SelectedAdvPort         = 3;
static uint32_t s_SelectedAdvResIdx       = 11;
static uint32_t s_SelectedAdvAspect       = 1;

static uint32_t s_SnapshotStdRes          = STD_RES_1080P;
static uint32_t s_SnapshotRGB             = RGB_STARTUP_ENABLED;
static uint32_t s_SnapshotVwiiMode        = VWII_MODE_FULL_RGB;
static uint32_t s_SnapshotConfigMode      = MODE_STANDARD;
static uint32_t s_SnapshotAutobootRegInit = AUTOBOOT_REGINIT_ENABLED;
static uint32_t s_SnapshotAdvRegion       = 1;
static uint32_t s_SnapshotAdvPort         = 3;
static uint32_t s_SnapshotAdvResIdx       = 11;
static uint32_t s_SnapshotAdvAspect       = 1;

struct PatchMutexGuard {
    PatchMutexGuard()  { OSLockMutex(&s_PatchMutex); }
    ~PatchMutexGuard() { OSUnlockMutex(&s_PatchMutex); }
};

struct ApplyVideoScopeGuard {
    ApplyVideoScopeGuard()  { s_InApplyVideoSettings.store(true); }
    ~ApplyVideoScopeGuard() { s_InApplyVideoSettings.store(false); }
};

static inline bool IsWiiUMenuTitle() {
    uint64_t tid = OSGetTitleID();
    return (tid == 0x0005001010040200ull ||
            tid == 0x0005001010040100ull ||
            tid == 0x0005001010040000ull);
}

static inline bool IsSDResolution(AVMTvResolution res) {
    return (res == AVM_TV_RESOLUTION_480I ||
            res == AVM_TV_RESOLUTION_480I_PAL60 ||
            res == AVM_TV_RESOLUTION_480P ||
            res == AVM_TV_RESOLUTION_576I ||
            res == AVM_TV_RESOLUTION_576P);
}

static bool IsWiiUSDSelected();

static uint32_t GetTVEState() {
    if (s_TVEStatePtrAddr == 0 || !OSIsAddressValid(s_TVEStatePtrAddr)) return 0;
    uint32_t state = DirectRead32(s_TVEStatePtrAddr);
    if (state == 0 || !OSIsAddressValid(state + 0x150)) return 0;
    return state;
}

static bool IsCurrentTVSD(int32_t overrideSD = -1) {
    if (overrideSD >= 0) {
        return (overrideSD != 0);
    }
    // Pure RAM read from tveState (ZERO avm.rpl / IPC calls — prevents soft-reboot freeze).
    // When HDMI is active (st == 6): inFmt == 0 is SD (480i/480p/576i/576p), 1/4/5 is HD.
    uint32_t state = GetTVEState();
    if (state != 0 && DirectRead32(state + 0x00) == 6u) {
        return (DirectRead32(state + 0x78) == 0u);
    }
    return IsWiiUSDSelected();
}

#ifdef DEBUG
static void LogTVEState(const char *tag) {
    uint32_t state = GetTVEState();
    if (!state) {
        LOG_I("[%s] tveState unavailable", tag);
        return;
    }

    uint32_t forceRgb  = (s_TVEForceRGBVarAddr && OSIsAddressValid(s_TVEForceRGBVarAddr)) ? DirectRead32(s_TVEForceRGBVarAddr) : 0xFFFFFFFFu;
    uint32_t dat53e0   = (s_TVEColorModeVarAddr && OSIsAddressValid(s_TVEColorModeVarAddr)) ? DirectRead32(s_TVEColorModeVarAddr) : 0xFFFFFFFFu;
    uint32_t hdmiState = DirectRead32(state + 0x00);
    uint32_t inFmt     = DirectRead32(state + 0x78);
    uint32_t outFmt    = DirectRead32(state + 0x7C);
    uint8_t  avi1      = DirectRead8(state + 0xA4);
    uint8_t  avi2      = DirectRead8(state + 0xA5);
    uint8_t  avi3      = DirectRead8(state + 0xA6);

    LOG_I("[%s] st=%u ForceRGB=%u DAT_53e0=%u in=%u out=%u AVI=%02X/%02X/%02X",
          tag, hdmiState, forceRgb, dat53e0, inFmt, outFmt, avi1, avi2, avi3);
}
#else
#define LogTVEState(tag) do { } while (0)
#endif

static bool PatchDCCompatVwiiFlag(bool enableVwii24Bit) {
    OSDynLoad_Module handleDC = 0;
    if (OSDynLoad_Acquire("dc.rpl", &handleDC) != 0 || handleDC == 0) {
        LOG_I("PatchDCCompatVwiiFlag: dc.rpl unavailable");
        return false;
    }

    void *pDCCompat = nullptr;
    if (OSDynLoad_FindExport(handleDC, OS_DYNLOAD_EXPORT_FUNC, "DCCompat", &pDCCompat) != 0 || !pDCCompat) {
        OSDynLoad_Release(handleDC);
        return false;
    }

    uint32_t implAddr = ResolveExportImpl(pDCCompat);
    if (!implAddr) {
        OSDynLoad_Release(handleDC);
        return false;
    }

    s_DCDelta = implAddr - GHIDRA_DC_COMPAT_IMPL;
    LOG_I("PatchDCCompatVwiiFlag(enableVwii24=%d) dcDelta=0x%08X", enableVwii24Bit ? 1 : 0, s_DCDelta);

    // 0x0200C154: ori r5, r3, 0x100 (0x60650100) <-> rlwinm r5, r3, 0, 24, 22 (0x5465062C)
    // vWii HD Full RGB: clears DVOA_ENABLE bit 8 = 0 (24-bit RGB handshake for dmcu.d.hex)
    // vWii SD / Stock:  restores 0x60650100 => bit 8 = 1 (16-bit YCbCr 4:2:2)
    PatchInstructionPair("DCCompat_vWii_DVOA24", GHIDRA_DC_COMPAT_DVOA_BIT8 + s_DCDelta, 0x60650100u, 0x5465062Cu, enableVwii24Bit);

    OSDynLoad_Release(handleDC);
    return true;
}

struct TVESymbols {
    void    *pForceRGB       = nullptr;
    uint32_t implAddr        = 0;
    uint16_t forceRgbLo16    = 0;
    bool     hasForceRgbLo16 = false;
};

static bool ResolveTVESymbols(OSDynLoad_Module handleTVE, TVESymbols &out) {
    if (OSDynLoad_FindExport(handleTVE, OS_DYNLOAD_EXPORT_FUNC, "TVESetForceRGBMode", &out.pForceRGB) != 0 || !out.pForceRGB) {
        return false;
    }

    out.implAddr = ResolveExportImpl(out.pForceRGB);
    if (!out.implAddr) return false;

    s_TVEDelta = out.implAddr - GHIDRA_TVE_FORCE_RGB_IMPL;

    if (OSIsAddressValid(out.implAddr + 4)) {
        uint32_t opLis = DirectRead32(out.implAddr);
        uint32_t opStw = DirectRead32(out.implAddr + 4);
        if ((opLis & 0xFFFF0000u) == 0x3D800000u &&
            ((opStw & 0xFFFF0000u) == 0x906C0000u || (opStw & 0xFFFF0000u) == 0x918C0000u)) {
            s_TVEForceRGBVarAddr = ResolvePPCAddr(opLis, opStw);
            out.forceRgbLo16     = static_cast<uint16_t>(opStw & 0xFFFFu);
            out.hasForceRgbLo16  = true;
        }
    }

    uint32_t addr0F58 = GHIDRA_TVE_FUN_02000F58 + s_TVEDelta;
    uint32_t addr0F60 = GHIDRA_TVE_FUN_02000F60 + s_TVEDelta;
    if (OSIsAddressValid(addr0F58) && OSIsAddressValid(addr0F60)) {
        uint32_t opLis = DirectRead32(addr0F58);
        uint32_t opLwz = DirectRead32(addr0F60);
        if ((opLis & 0xFFFF0000u) == 0x3C800000u && (opLwz & 0xFFFF0000u) == 0x80840000u) {
            s_TVEStatePtrAddr = ResolvePPCAddr(opLis, opLwz);
        }
    }

    if (s_TVEColorModeVarAddr == 0) {
        void *pSetAll = nullptr;
        if (OSDynLoad_FindExport(handleTVE, OS_DYNLOAD_EXPORT_FUNC, "TVESetAll", &pSetAll) == 0 && pSetAll) {
            uint32_t setAllAddr = ResolveExportImpl(pSetAll);
            if (setAllAddr && OSIsAddressValid(setAllAddr + 0x28) && OSIsAddressValid(setAllAddr + 0x2C)) {
                uint32_t opLis  = DirectRead32(setAllAddr + 0x28);
                uint32_t opLwzu = DirectRead32(setAllAddr + 0x2C);
                if ((opLis & 0xFFFF0000u) == 0x3F600000u && (opLwzu & 0xFFFF0000u) == 0x841B0000u) {
                    s_TVEColorModeVarAddr = ResolvePPCAddr(opLis, opLwzu) + 8;
                }
            }
        }
    }

    return true;
}

static void PatchTVEColorPipeline(bool enableWiiURGB, bool enableVwiiRGB, bool hasForceRgbLo16, uint16_t forceRgbLo16) {
    // 1. FUN_020167a4: AVI InfoFrame PB1=RGB + PB3 Full Range (Q1:Q0=10)
    if (hasForceRgbLo16) {
        const uint32_t orig681C   = 0x80E90000u | forceRgbLo16; // lwz r7, lo(ForceRGB)(r9)
        const uint32_t target681C = (enableWiiURGB && !enableVwiiRGB) ? 0x80E3000Cu : orig681C;
        PatchInstructionPair("AVI_PB1_Load0", GHIDRA_TVE_AVI_PB1_LOAD0 + s_TVEDelta, orig681C, 0x80E3000Cu, target681C != orig681C);

        const uint32_t valid6824[] = { 0x40820038u, 0x48000038u, 0x41820038u }; // bne / b / beq 0x0201685c
        const uint32_t target6824  = !enableWiiURGB ? 0x40820038u
                                   : (enableVwiiRGB ? 0x48000038u : 0x41820038u);
        PatchInstructionMulti("AVI_PB1_RGB_0", GHIDRA_TVE_AVI_PB1_BNE0 + s_TVEDelta, target6824, valid6824, 3);
    } else {
        PatchInstructionPair("AVI_PB1_RGB_0", GHIDRA_TVE_AVI_PB1_BNE0 + s_TVEDelta, 0x40820038u, 0x48000038u, enableVwiiRGB);
    }
    PatchInstructionPair("AVI_PB1_RGB_1", GHIDRA_TVE_AVI_PB1_BNE1 + s_TVEDelta, 0x40820018u, 0x48000018u, enableVwiiRGB);
    PatchInstructionPair("AVI_PB3_SD",    GHIDRA_TVE_AVI_PB3_SD   + s_TVEDelta, 0x39000000u, 0x39000008u, enableWiiURGB);
    PatchInstructionPair("AVI_PB3_HD",    GHIDRA_TVE_AVI_PB3_HD   + s_TVEDelta, 0x39000010u, 0x39000018u, enableWiiURGB);

    // 2a. Wii U HD (colorMode=2): in=5 (0x08), out=5 (0x08) => C2 = 0x88 (Full->Full 1:1)
    PatchInstructionPair("6614_WiiU_HD_Out8", GHIDRA_TVE_6614_WIIU_HD_OUT + s_TVEDelta, 0x39800004u, 0x39800005u, enableWiiURGB);

    // 2b. vWii HD (colorMode=0/1): in=5 (0x08), out=5 (0x08) => C2 = 0x88 (Full->Full 1:1, keeps AVI Q=FULL(10))
    //     or stock C2 = 0x44 when disabled
    const uint32_t valid6668[] = { 0x39600001u, 0x39600004u, 0x39600005u }; // li r11, 1 / 4 / 5
    const uint32_t target6668  = enableVwiiRGB ? 0x39600005u : 0x39600001u;
    PatchInstructionMulti("6614_vWii_HD_In8", GHIDRA_TVE_6614_VWII_HD_IN  + s_TVEDelta, target6668, valid6668, 3);
    PatchInstructionPair("6614_ForceRGB_HD0", GHIDRA_TVE_6614_HD0_BNE     + s_TVEDelta, 0x4082007Cu, 0x4800007Cu, enableVwiiRGB);
    PatchInstructionPair("6614_ForceRGB_HD1", GHIDRA_TVE_6614_HD1_BNE     + s_TVEDelta, 0x40820058u, 0x48000058u, enableVwiiRGB);
    PatchInstructionPair("6614_vWii_HD_Out8", GHIDRA_TVE_6614_VWII_HD_OUT + s_TVEDelta, 0x39400004u, 0x39400005u, enableVwiiRGB);

    // 2c. SD branch (0x020166CC..0x020166E8) — Wii U SD & vWii SD (480i/480p/576i/576p):
    //     - Disabled:               100% stock
    //     - WiiU Full + vWii Full:  both Wii U SD & vWii SD => in=0, out=5 (C2=0x08, BT.601 -> Full RGB 0-255)
    //     - WiiU Full + vWii Stock: Wii U SD => in=0, out=5 (C2=0x08); vWii SD => in=0, out=0 (C2=0x00)
    if (hasForceRgbLo16) {
        const uint32_t orig66CC    = 0x818B0000u | forceRgbLo16; // lwz r12, lo(ForceRGB)(r11)
        const uint32_t valid66E0[] = { 0x91830014u, 0x39600005u, 0x40820008u }; // stw r12,0x14(r3) / li r11,5 / bne 66e8
        const uint32_t tgt66E0     = !enableWiiURGB ? 0x91830014u
                                   : (enableVwiiRGB ? 0x39600005u : 0x40820008u);

        PatchInstructionPair("6614_SD_Load",  GHIDRA_TVE_6614_SD_LOAD  + s_TVEDelta, orig66CC,    0x8183000Cu, enableWiiURGB);
        PatchInstructionPair("6614_SD_Bne",   GHIDRA_TVE_6614_SD_BNE   + s_TVEDelta, 0x40820014u, 0x90030018u, enableWiiURGB);
        PatchInstructionMulti("6614_SD_Slot1", GHIDRA_TVE_6614_SD_SLOT1 + s_TVEDelta, tgt66E0, valid66E0, 3);
        PatchInstructionPair("6614_SD_Slot2", GHIDRA_TVE_6614_SD_SLOT2 + s_TVEDelta, 0x39600000u, 0x38000005u, enableWiiURGB);
        PatchInstructionPair("6614_SD_Slot3", GHIDRA_TVE_6614_SD_SLOT3 + s_TVEDelta, 0x91630018u, 0x90030014u, enableWiiURGB);
    }
}

static void PatchTVEReg05AndForceRGB(uint32_t implAddr, void *pForceRGB, bool enableVwii24Bit) {
    // MN864718 0x00:0x05: clear bit 4 & bit 3 (0xA0) for 24-bit HD vWii, keep stock 16-bit (0xB8) for SD & Stock vWii
    PatchInstructionPair("Reg05_Cmd67_Bit4", GHIDRA_TVE_WIICOMPAT_REG05_67_B4 + s_TVEDelta, 0x60E50010u, 0x54E50734u, enableVwii24Bit);
    PatchInstructionPair("Reg05_Cmd67_Bit3", GHIDRA_TVE_WIICOMPAT_REG05_67_B3 + s_TVEDelta, 0x39600001u, 0x39600000u, enableVwii24Bit);
    PatchInstructionPair("Reg05_Cmd63",      GHIDRA_TVE_WIICOMPAT_REG05_63    + s_TVEDelta, 0x65083800u, 0x65082000u, enableVwii24Bit);

    // ForceRGB lock (DAT_10003b28): only needed for vWii HD 24-bit (Wii U HD/SD & vWii SD are handled directly in .text)
    if (OSIsAddressValid(implAddr + 4)) {
        uint32_t writeOp = DirectRead32(implAddr + 4);
        if ((writeOp & 0xFFFF0000u) == 0x906C0000u || (writeOp & 0xFFFF0000u) == 0x918C0000u) {
            uint16_t offset = static_cast<uint16_t>(writeOp & 0xFFFFu);
            uint32_t newOp  = enableVwii24Bit ? (0x918C0000u | offset) : (0x906C0000u | offset);
            if (writeOp != newOp) {
                bool ok = WriteKernelSafe32(implAddr + 4, newOp);
                (void) ok;
                LOG_I("Patch [ForceRGB_Lock] @ 0x%08X: 0x%08X -> 0x%08X (%s, read=0x%08X)",
                      implAddr + 4, writeOp, newOp, ok ? "OK" : "FAIL", DirectRead32(implAddr + 4));
            }
        }
    }

    TVESetForceRGBMode_t pTVESetForceRGBMode = reinterpret_cast<TVESetForceRGBMode_t>(pForceRGB);
    pTVESetForceRGBMode(enableVwii24Bit ? 1 : 0);
}

static bool PatchTVEFullRGBHardware(bool enableWiiURGB, uint32_t vwiiMode, int32_t overrideSD = -1) {
    PatchMutexGuard lock;

    OSDynLoad_Module handleTVE = 0;
    if (OSDynLoad_Acquire("tve.rpl", &handleTVE) != 0 || handleTVE == 0) return false;

    TVESymbols sym;
    if (!ResolveTVESymbols(handleTVE, sym)) {
        OSDynLoad_Release(handleTVE);
        return false;
    }

    bool enableVwiiRGB   = enableWiiURGB && (vwiiMode == VWII_MODE_FULL_RGB);
    bool isCurrentSD     = IsCurrentTVSD(overrideSD);
    bool enableVwii24Bit = enableVwiiRGB && !isCurrentSD;

    LOG_I("PatchTVEFullRGBHardware(wiiu=%d, vwiiRGB=%d, sd=%d, vwii24=%d) tveDelta=0x%08X",
          enableWiiURGB ? 1 : 0, enableVwiiRGB ? 1 : 0, isCurrentSD ? 1 : 0, enableVwii24Bit ? 1 : 0, s_TVEDelta);

    PatchTVEColorPipeline(enableWiiURGB, enableVwiiRGB, sym.hasForceRgbLo16, sym.forceRgbLo16);
    PatchTVEReg05AndForceRGB(sym.implAddr, sym.pForceRGB, enableVwii24Bit);

    OSDynLoad_Release(handleTVE);

    // Handshake dc.rpl -> dmcu.d.hex (DVOA_ENABLE bit 8: 0 for HD 24-bit, 1 for SD 16-bit / Stock)
    PatchDCCompatVwiiFlag(enableVwii24Bit);
    return true;
}

struct ResolutionEntry {
    const char *name;
    AVMTvResolution value;
};

static constexpr ResolutionEntry g_AdvResolutions[] = {
    {"480i (60Hz - Analog only)", AVM_TV_RESOLUTION_480I},
    {"480i PAL60 (60Hz - Analog only)", AVM_TV_RESOLUTION_480I_PAL60},
    {"480p (60Hz)", AVM_TV_RESOLUTION_480P},
    {"576i (50Hz - Analog only)", AVM_TV_RESOLUTION_576I},
    {"576p (50Hz - 720p on HDMI)", AVM_TV_RESOLUTION_576P},
    {"720p 3D (60Hz)", AVM_TV_RESOLUTION_720P_3D},
    {"720p (50Hz - glitchy GamePad)", AVM_TV_RESOLUTION_720P_50HZ},
    {"720p (60Hz)", AVM_TV_RESOLUTION_720P},
    {"1080i (50Hz - glitchy GamePad)", AVM_TV_RESOLUTION_1080I_50HZ},
    {"1080i (60Hz)", AVM_TV_RESOLUTION_1080I},
    {"1080p (50Hz - glitchy GamePad)", AVM_TV_RESOLUTION_1080P_50HZ},
    {"1080p (60Hz)", AVM_TV_RESOLUTION_1080P}
};

static constexpr size_t g_AdvResolutionsCount = sizeof(g_AdvResolutions) / sizeof(g_AdvResolutions[0]);
static WUPSConfigItemMultipleValues::ValuePair s_AdvResValuePairs[g_AdvResolutionsCount];

static void BuildAdvResValuePairs() {
    for (size_t i = 0; i < g_AdvResolutionsCount; ++i) {
        s_AdvResValuePairs[i].value = static_cast<uint32_t>(i);
        s_AdvResValuePairs[i].name  = g_AdvResolutions[i].name;
    }
}

static constexpr TVEPort g_PortHardwareMap[] = { (TVEPort) 2, (TVEPort) 3, (TVEPort) 1, (TVEPort) 0 };
static constexpr size_t  g_PortHardwareCount = sizeof(g_PortHardwareMap) / sizeof(g_PortHardwareMap[0]);

static inline uint32_t SafeAdvResIdx() {
    return (s_SelectedAdvResIdx < g_AdvResolutionsCount)
        ? s_SelectedAdvResIdx
        : static_cast<uint32_t>(g_AdvResolutionsCount - 1);
}

static inline uint32_t SafeAdvPortIdx() {
    return (s_SelectedAdvPort < g_PortHardwareCount) ? s_SelectedAdvPort : 3u;
}

static constexpr WUPSConfigItemMultipleValues::ValuePair s_StdResolutionsList[] = {
    {STD_RES_480P,  "480p"},
    {STD_RES_720P,  "720p"},
    {STD_RES_1080I, "1080i"},
    {STD_RES_1080P, "1080p"},
};

static constexpr WUPSConfigItemMultipleValues::ValuePair s_RGBStartupList[] = {
    {RGB_STARTUP_DISABLED, "Disabled (Limited 16-235)"},
    {RGB_STARTUP_ENABLED,  "Enabled (Full RGB 0-255)"},
};

static constexpr WUPSConfigItemMultipleValues::ValuePair s_VwiiModeList[] = {
    {VWII_MODE_STOCK,    "Stock YCbCr 4:2:2 (Auto 50p/60p)"},
    {VWII_MODE_FULL_RGB, "Full RGB 0-255 (Auto 50p/60p)"},
};

static constexpr WUPSConfigItemMultipleValues::ValuePair s_ConfigModeList[] = {
    {MODE_STANDARD,           "Standard"},
    {MODE_VIDEO_MODE_CHANGER, "Video Mode Changer"},
};

static constexpr WUPSConfigItemMultipleValues::ValuePair s_AutobootRegInitList[] = {
    {AUTOBOOT_REGINIT_DISABLED, "Disabled"},
    {AUTOBOOT_REGINIT_ENABLED,  "Enabled"},
};

static constexpr WUPSConfigItemMultipleValues::ValuePair s_AdvRegionList[] = { {0, "PAL"}, {1, "NTSC"} };
static constexpr WUPSConfigItemMultipleValues::ValuePair s_AdvPortList[]   = { {0, "Composite"}, {1, "SCART"}, {2, "Component"}, {3, "HDMI"} };
static constexpr WUPSConfigItemMultipleValues::ValuePair s_AdvAspectList[] = { {0, "4:3"}, {1, "16:9"} };

static constexpr int32_t CONFIG_SCHEMA_VERSION = 1;

static void SaveConfig() {
    WUPSStorageAPI_StoreInt(WUPS_STORAGE_ROOT_ITEM, "config_version", CONFIG_SCHEMA_VERSION);
    WUPSStorageAPI_StoreInt(WUPS_STORAGE_ROOT_ITEM, "autoboot_reg_init", static_cast<int32_t>(s_SelectedAutobootRegInit));
    WUPSStorageAPI_StoreInt(WUPS_STORAGE_ROOT_ITEM, "std_res", static_cast<int32_t>(s_SelectedStdRes));
    WUPSStorageAPI_StoreInt(WUPS_STORAGE_ROOT_ITEM, "rgb_mode", static_cast<int32_t>(s_SelectedRGB));
    WUPSStorageAPI_StoreInt(WUPS_STORAGE_ROOT_ITEM, "vwii_mode", static_cast<int32_t>(s_SelectedVwiiMode));
    WUPSStorageAPI_StoreInt(WUPS_STORAGE_ROOT_ITEM, "config_mode", static_cast<int32_t>(s_SelectedConfigMode));
    WUPSStorageAPI_StoreInt(WUPS_STORAGE_ROOT_ITEM, "vmc_region", static_cast<int32_t>(s_SelectedAdvRegion));
    WUPSStorageAPI_StoreInt(WUPS_STORAGE_ROOT_ITEM, "vmc_port", static_cast<int32_t>(s_SelectedAdvPort));
    WUPSStorageAPI_StoreInt(WUPS_STORAGE_ROOT_ITEM, "vmc_res", static_cast<int32_t>(s_SelectedAdvResIdx));
    WUPSStorageAPI_StoreInt(WUPS_STORAGE_ROOT_ITEM, "vmc_aspect", static_cast<int32_t>(s_SelectedAdvAspect));
    WUPSStorageAPI_SaveStorage(WUPS_STORAGE_ROOT_ITEM);
    LOG_I("Configuration saved (v%d).", CONFIG_SCHEMA_VERSION);
}

static void LoadConfig() {
    int32_t val          = 0;
    int32_t savedVersion = 0;
    bool    needsMigrate = (WUPSStorageAPI_GetInt(WUPS_STORAGE_ROOT_ITEM, "config_version", &savedVersion) != WUPS_STORAGE_ERROR_SUCCESS) ||
                           (savedVersion < CONFIG_SCHEMA_VERSION);

    if (WUPSStorageAPI_GetInt(WUPS_STORAGE_ROOT_ITEM, "autoboot_reg_init", &val) == WUPS_STORAGE_ERROR_SUCCESS) {
        uint32_t clean = (val == 0) ? AUTOBOOT_REGINIT_DISABLED : AUTOBOOT_REGINIT_ENABLED;
        if (val != static_cast<int32_t>(clean)) needsMigrate = true;
        s_SelectedAutobootRegInit = clean;
    }
    if (WUPSStorageAPI_GetInt(WUPS_STORAGE_ROOT_ITEM, "std_res", &val) == WUPS_STORAGE_ERROR_SUCCESS) {
        uint32_t clean = (val >= 0 && val <= 3) ? static_cast<uint32_t>(val) : STD_RES_1080P;
        if (val != static_cast<int32_t>(clean)) needsMigrate = true;
        s_SelectedStdRes = clean;
    }
    if (WUPSStorageAPI_GetInt(WUPS_STORAGE_ROOT_ITEM, "rgb_mode", &val) == WUPS_STORAGE_ERROR_SUCCESS) {
        uint32_t clean = (val == 0) ? RGB_STARTUP_DISABLED : RGB_STARTUP_ENABLED;
        if (val != static_cast<int32_t>(clean)) needsMigrate = true;
        s_SelectedRGB = clean;
    }
    if (WUPSStorageAPI_GetInt(WUPS_STORAGE_ROOT_ITEM, "vwii_mode", &val) == WUPS_STORAGE_ERROR_SUCCESS) {
        // Automatically migrates legacy beta values (> 1) to VWII_MODE_FULL_RGB
        uint32_t clean = (val == 0) ? VWII_MODE_STOCK : VWII_MODE_FULL_RGB;
        if (val != static_cast<int32_t>(clean)) needsMigrate = true;
        s_SelectedVwiiMode = clean;
    }
    if (WUPSStorageAPI_GetInt(WUPS_STORAGE_ROOT_ITEM, "config_mode", &val) == WUPS_STORAGE_ERROR_SUCCESS) {
        uint32_t clean = (val == 1) ? MODE_VIDEO_MODE_CHANGER : MODE_STANDARD;
        if (val != static_cast<int32_t>(clean)) needsMigrate = true;
        s_SelectedConfigMode = clean;
    }
    if (WUPSStorageAPI_GetInt(WUPS_STORAGE_ROOT_ITEM, "vmc_region", &val) == WUPS_STORAGE_ERROR_SUCCESS) {
        uint32_t clean = (val == 0) ? 0u : 1u;
        if (val != static_cast<int32_t>(clean)) needsMigrate = true;
        s_SelectedAdvRegion = clean;
    }
    if (WUPSStorageAPI_GetInt(WUPS_STORAGE_ROOT_ITEM, "vmc_port", &val) == WUPS_STORAGE_ERROR_SUCCESS) {
        uint32_t clean = (val >= 0 && val <= 3) ? static_cast<uint32_t>(val) : 3u;
        if (val != static_cast<int32_t>(clean)) needsMigrate = true;
        s_SelectedAdvPort = clean;
    }
    if (WUPSStorageAPI_GetInt(WUPS_STORAGE_ROOT_ITEM, "vmc_res", &val) == WUPS_STORAGE_ERROR_SUCCESS) {
        uint32_t maxIdx = static_cast<uint32_t>(g_AdvResolutionsCount) - 1;
        uint32_t clean  = (val >= 0 && static_cast<uint32_t>(val) <= maxIdx) ? static_cast<uint32_t>(val) : maxIdx;
        if (val != static_cast<int32_t>(clean)) needsMigrate = true;
        s_SelectedAdvResIdx = clean;
    }
    if (WUPSStorageAPI_GetInt(WUPS_STORAGE_ROOT_ITEM, "vmc_aspect", &val) == WUPS_STORAGE_ERROR_SUCCESS) {
        uint32_t clean = (val == 0) ? 0u : 1u;
        if (val != static_cast<int32_t>(clean)) needsMigrate = true;
        s_SelectedAdvAspect = clean;
    }

    if (needsMigrate) {
        LOG_I("Migrating legacy beta config (v%d -> v%d)...", savedVersion, CONFIG_SCHEMA_VERSION);
        SaveConfig();
    } else {
        LOG_I("Configuration loaded (v%d).", savedVersion);
    }
}

static AVMTvResolution GetTargetStdResolution() {
    switch (s_SelectedStdRes) {
        case STD_RES_480P:  return AVM_TV_RESOLUTION_480P;
        case STD_RES_720P:  return AVM_TV_RESOLUTION_720P;
        case STD_RES_1080I: return AVM_TV_RESOLUTION_1080I;
        case STD_RES_1080P:
        default:            return AVM_TV_RESOLUTION_1080P;
    }
}

static bool IsWiiUSDSelected() {
    if (s_SelectedConfigMode == MODE_VIDEO_MODE_CHANGER) {
        return IsSDResolution(g_AdvResolutions[SafeAdvResIdx()].value);
    }
    return IsSDResolution(GetTargetStdResolution());
}

static void InvalidateTVECacheForReapply(bool isSD) {
    if (s_TVEColorModeVarAddr != 0 && OSIsAddressValid(s_TVEColorModeVarAddr)) {
        uint32_t dummyColorMode = isSD ? 2u : 0u;
        *reinterpret_cast<volatile uint32_t *>(s_TVEColorModeVarAddr) = dummyColorMode;
        DCFlushRange(reinterpret_cast<void *>(s_TVEColorModeVarAddr & ~0x1Fu), 0x20);
    }
    uint32_t state = GetTVEState();
    if (state != 0) {
        uint32_t dummyInFmt = isSD ? 1u : 4u;
        *reinterpret_cast<volatile uint32_t *>(state + 0x78) = dummyInFmt;
        DCFlushRange(reinterpret_cast<void *>((state + 0x78) & ~0x1Fu), 0x20);
    }
}

static void ApplyAdvancedVideoMode(OSDynLoad_Module handleAVM) {
    AVMSetTVTileMode_t       pTileMode = nullptr;
    AVMSetTVVideoRegion_t    pVideoReg = nullptr;
    AVMSetTVOutPort_t        pOutPort  = nullptr;
    AVMSetTVScanResolution_t pScanRes  = nullptr;
    AVMSetTVScanMode_t       pScanMode = nullptr;
    AVMSetTVAspectRatio_t    pAspect   = nullptr;
    AVMDebugIsNTSC_t         pIsNTSC   = nullptr;
    AVMGetTVScanMode_t       pGetRes   = nullptr;
    AVMGetTVAspectRatio_t    pGetAsp   = nullptr;

    OSDynLoad_FindExport(handleAVM, OS_DYNLOAD_EXPORT_FUNC, "AVMSetTVTileMode", reinterpret_cast<void **>(&pTileMode));
    OSDynLoad_FindExport(handleAVM, OS_DYNLOAD_EXPORT_FUNC, "AVMSetTVVideoRegion", reinterpret_cast<void **>(&pVideoReg));
    OSDynLoad_FindExport(handleAVM, OS_DYNLOAD_EXPORT_FUNC, "AVMSetTVOutPort", reinterpret_cast<void **>(&pOutPort));
    OSDynLoad_FindExport(handleAVM, OS_DYNLOAD_EXPORT_FUNC, "AVMSetTVScanResolution", reinterpret_cast<void **>(&pScanRes));
    OSDynLoad_FindExport(handleAVM, OS_DYNLOAD_EXPORT_FUNC, "AVMSetTVScanMode", reinterpret_cast<void **>(&pScanMode));
    OSDynLoad_FindExport(handleAVM, OS_DYNLOAD_EXPORT_FUNC, "AVMSetTVAspectRatio", reinterpret_cast<void **>(&pAspect));
    OSDynLoad_FindExport(handleAVM, OS_DYNLOAD_EXPORT_FUNC, "AVMDebugIsNTSC", reinterpret_cast<void **>(&pIsNTSC));
    OSDynLoad_FindExport(handleAVM, OS_DYNLOAD_EXPORT_FUNC, "AVMGetTVScanMode", reinterpret_cast<void **>(&pGetRes));
    OSDynLoad_FindExport(handleAVM, OS_DYNLOAD_EXPORT_FUNC, "AVMGetTVAspectRatio", reinterpret_cast<void **>(&pGetAsp));

    bool    hasPort = false;
    TVEPort curPort = g_PortHardwareMap[3];
    OSDynLoad_Module handleTVE = 0;
    if (OSDynLoad_Acquire("tve.rpl", &handleTVE) == 0 && handleTVE != 0) {
        TVEGetCurrentPort_t pGetPort = nullptr;
        if (OSDynLoad_FindExport(handleTVE, OS_DYNLOAD_EXPORT_FUNC, "TVEGetCurrentPort", reinterpret_cast<void **>(&pGetPort)) == 0 && pGetPort) {
            curPort = pGetPort();
            hasPort = true;
        }
        OSDynLoad_Release(handleTVE);
    }

    AVMTvResolution  targetRes    = g_AdvResolutions[SafeAdvResIdx()].value;
    TVEPort          targetPort   = g_PortHardwareMap[SafeAdvPortIdx()];
    bool             wantNTSC     = (s_SelectedAdvRegion == 1);
    AVMTvVideoRegion targetReg    = wantNTSC ? AVM_TV_VIDEO_REGION_NTSC : AVM_TV_VIDEO_REGION_PAL;
    AVMTvAspectRatio targetAspect = static_cast<AVMTvAspectRatio>(s_SelectedAdvAspect);

    bool hasNTSC = (pIsNTSC != nullptr);
    bool curNTSC = hasNTSC ? (pIsNTSC() != 0) : wantNTSC;

    constexpr AVMTvResolution kInvalidRes = static_cast<AVMTvResolution>(0xFFFFFFFFu);
    AVMTvResolution curRes = kInvalidRes;
    if (pGetRes) {
        pGetRes(&curRes);
    }
    bool hasRes = (curRes != kInvalidRes);

    AVMTvAspectRatio curAspect = targetAspect;
    bool hasAspect = (pGetAsp != nullptr) && (pGetAsp(&curAspect) != 0);

    // On the Wii U Menu (GX2), keep TileMode at 4 (2D_TILED_THIN1) — never 0 or 1 (OSScreen)
    if (pTileMode && IsWiiUMenuTitle()) {
        pTileMode(GX2_TV_TILE_MODE_2D_TILED_THIN1);
    }

    bool regionChanged = hasNTSC && (curNTSC != wantNTSC);
    bool portChanged   = hasPort && (curPort != targetPort);
    bool resChanged    = !hasRes || (curRes != targetRes);

    if (regionChanged && pVideoReg) {
        int32_t rc = pVideoReg(targetReg, targetPort, targetRes);
        (void) rc;
        LOG_I("AVMSetTVVideoRegion(reg=%d, port=%d, res=%d) -> rc=%d",
              static_cast<int>(targetReg), static_cast<int>(targetPort), static_cast<int>(targetRes), rc);
    } else if (portChanged && pOutPort) {
        int32_t rc = pOutPort(targetPort, targetRes);
        (void) rc;
        LOG_I("AVMSetTVOutPort(port=%d, res=%d) -> rc=%d",
              static_cast<int>(targetPort), static_cast<int>(targetRes), rc);
    } else if (resChanged && pScanRes) {
        int32_t rc = pScanRes(targetRes);
        (void) rc;
        LOG_I("AVMSetTVScanResolution(res=%d) -> rc=%d", static_cast<int>(targetRes), rc);
    } else if (pScanMode) {
        // SD modes (480i/480p/576i/576p) use YCbCr 4:2:2 (colorMode=3) on dc.rpl; HD uses RGB (colorMode=2)
        uint32_t scanColorMode = IsSDResolution(targetRes) ? 3u : 2u;
        int32_t  rc            = pScanMode(static_cast<uint32_t>(targetRes), scanColorMode, static_cast<int32_t>(targetPort));
        (void) rc;
        LOG_I("AVMSetTVScanMode(mode=%u, colorMode=%u, port=%d) -> rc=%d",
              static_cast<uint32_t>(targetRes), scanColorMode, static_cast<int>(targetPort), rc);
    } else if (pScanRes) {
        int32_t rc = pScanRes(targetRes);
        (void) rc;
        LOG_I("AVMSetTVScanResolution(fallback res=%d) -> rc=%d", static_cast<int>(targetRes), rc);
    }

    if (pAspect && (!hasAspect || curAspect != targetAspect)) {
        pAspect(targetAspect);
    }
}

static void ApplyVideoSettingsDirect(bool forceReginit = false) {
    ApplyVideoScopeGuard guard;
    bool    enableRGB  = (s_SelectedRGB == RGB_STARTUP_ENABLED);
    int32_t overrideSD = forceReginit ? (IsWiiUSDSelected() ? 1 : 0) : -1;
    PatchTVEFullRGBHardware(enableRGB, s_SelectedVwiiMode, overrideSD);

    if (!forceReginit) return;

    OSDynLoad_Module handleAVM = 0;
    if (OSDynLoad_Acquire("avm.rpl", &handleAVM) != 0 || handleAVM == 0) return;

    InvalidateTVECacheForReapply(IsWiiUSDSelected());

    if (s_SelectedConfigMode == MODE_STANDARD) {
        AVMTvResolution targetRes = GetTargetStdResolution();
        bool            isSD      = IsSDResolution(targetRes);

        AVMGetTVScanMode_t       pGetRes   = nullptr;
        AVMSetTVScanResolution_t pScanRes  = nullptr;
        AVMSetTVScanMode_t       pScanMode = nullptr;
        OSDynLoad_FindExport(handleAVM, OS_DYNLOAD_EXPORT_FUNC, "AVMGetTVScanMode", reinterpret_cast<void **>(&pGetRes));
        OSDynLoad_FindExport(handleAVM, OS_DYNLOAD_EXPORT_FUNC, "AVMSetTVScanResolution", reinterpret_cast<void **>(&pScanRes));
        OSDynLoad_FindExport(handleAVM, OS_DYNLOAD_EXPORT_FUNC, "AVMSetTVScanMode", reinterpret_cast<void **>(&pScanMode));

        constexpr AVMTvResolution kInvalidRes = static_cast<AVMTvResolution>(0xFFFFFFFFu);
        AVMTvResolution curRes = kInvalidRes;
        if (pGetRes) {
            pGetRes(&curRes);
        }
        bool resChanged = (curRes == kInvalidRes) || (curRes != targetRes);

        if (resChanged && pScanRes) {
            int32_t rc = pScanRes(targetRes);
            (void) rc;
            LOG_I("AVMSetTVScanResolution(res=%d) -> rc=%d", static_cast<int>(targetRes), rc);
        } else if (pScanMode) {
            // SD (480p) uses YCbCr 4:2:2 (colorMode=3) on dc.rpl; HD (720p/1080i/1080p) uses RGB (colorMode=2)
            uint32_t scanColorMode = isSD ? 3u : 2u;
            int32_t  rc            = pScanMode(static_cast<uint32_t>(targetRes), scanColorMode, 0);
            (void) rc;
            LOG_I("AVMSetTVScanMode(mode=%u, colorMode=%u, port=0) -> rc=%d",
                  static_cast<uint32_t>(targetRes), scanColorMode, rc);
        }
    } else {
        ApplyAdvancedVideoMode(handleAVM);
    }

    OSDynLoad_Release(handleAVM);

#ifdef DEBUG
    OSSleepTicks(OSMillisecondsToTicks(800));
    LogTVEState("PostScanMode");
#endif
}

static OSThread s_AutobootThread;
static uint8_t *s_AutobootStack         = nullptr;
static std::atomic<bool> s_AutobootCancelled{false};
static bool              s_AutobootThreadCreated = false;

static int AutobootThreadEntry(int argc, const char **argv) {
    (void) argc;
    (void) argv;
    uint32_t myGen = s_AppGen.load();
    LOG_I("Autoboot (gen=%u): waiting %ums for stabilization...", myGen, AUTOBOOT_STABILIZATION_DELAY_MS);

    for (uint32_t elapsed = 0; elapsed < AUTOBOOT_STABILIZATION_DELAY_MS; elapsed += 100) {
        if (s_AutobootCancelled.load() || myGen != s_AppGen.load()) {
            LOG_I("Autoboot (gen=%u): cancelled during wait.", myGen);
            return 0;
        }
        OSSleepTicks(OSMillisecondsToTicks(100));
    }

    // Do not interrupt the user if the WUPS config menu is currently open
    while (s_ConfigMenuOpen.load()) {
        if (s_AutobootCancelled.load() || myGen != s_AppGen.load()) {
            LOG_I("Autoboot (gen=%u): cancelled while config menu open.", myGen);
            return 0;
        }
        OSSleepTicks(OSMillisecondsToTicks(100));
    }

    if (s_AutobootCancelled.load() || myGen != s_AppGen.load()) {
        LOG_I("Autoboot (gen=%u): cancelled.", myGen);
        return 0;
    }
    if (!IsWiiUMenuTitle()) {
        LOG_I("Autoboot (gen=%u): left Wii U Menu.", myGen);
        return 0;
    }
    if (s_SelectedAutobootRegInit != AUTOBOOT_REGINIT_ENABLED ||
        (s_SelectedRGB != RGB_STARTUP_ENABLED && s_SelectedConfigMode != MODE_VIDEO_MODE_CHANGER)) {
        LOG_I("Autoboot (gen=%u): disabled by config.", myGen);
        return 0;
    }

    bool readyToApply = false;
    OSDynLoad_Module handleAVM = 0;
    if (OSDynLoad_Acquire("avm.rpl", &handleAVM) == 0 && handleAVM != 0) {
        AVMIsAVOutReady_t pIsReady = nullptr;
        OSDynLoad_FindExport(handleAVM, OS_DYNLOAD_EXPORT_FUNC, "AVMIsAVOutReady", reinterpret_cast<void **>(&pIsReady));
        int retries = 0;
        while (pIsReady && !pIsReady() && retries < 20 && !s_AutobootCancelled.load() && myGen == s_AppGen.load()) {
            OSSleepTicks(OSMillisecondsToTicks(100));
            retries++;
        }
        readyToApply = !s_AutobootCancelled.load() && !s_ConfigMenuOpen.load() && myGen == s_AppGen.load() && IsWiiUMenuTitle();
        OSDynLoad_Release(handleAVM);
    }

    if (readyToApply) {
        s_ColdBootExecuted.store(true);
        ApplyVideoSettingsDirect(true);
        LOG_I("Autoboot (gen=%u) completed.", myGen);
    }
    return 0;
}

static void CleanupAutobootThread() {
    if (s_AutobootThreadCreated) {
        s_AutobootCancelled.store(true);
        OSJoinThread(&s_AutobootThread, nullptr);
        s_AutobootThreadCreated = false;
    }
    if (s_AutobootStack) {
        free(s_AutobootStack);
        s_AutobootStack = nullptr;
    }
}

void stdResChanged(ConfigItemMultipleValues *, uint32_t val) { s_SelectedStdRes = val; }
void rgbStartupChanged(ConfigItemMultipleValues *, uint32_t val) { s_SelectedRGB = val; }
void vwiiModeChanged(ConfigItemMultipleValues *, uint32_t val) { s_SelectedVwiiMode = val; }
void configModeChanged(ConfigItemMultipleValues *, uint32_t val) { s_SelectedConfigMode = val; }
void autobootRegInitChanged(ConfigItemMultipleValues *, uint32_t val) { s_SelectedAutobootRegInit = val; }
void advRegionChanged(ConfigItemMultipleValues *, uint32_t val) { s_SelectedAdvRegion = val; }
void advPortChanged(ConfigItemMultipleValues *, uint32_t val) { s_SelectedAdvPort = val; }
void advResChanged(ConfigItemMultipleValues *, uint32_t val) { s_SelectedAdvResIdx = val; }
void advAspectChanged(ConfigItemMultipleValues *, uint32_t val) { s_SelectedAdvAspect = val; }

WUPSConfigAPICallbackStatus ConfigMenuOpenedCallback(WUPSConfigCategoryHandle rootHandle) {
    s_ConfigMenuOpen.store(true);

    s_SnapshotStdRes          = s_SelectedStdRes;
    s_SnapshotRGB             = s_SelectedRGB;
    s_SnapshotVwiiMode        = s_SelectedVwiiMode;
    s_SnapshotConfigMode      = s_SelectedConfigMode;
    s_SnapshotAutobootRegInit = s_SelectedAutobootRegInit;
    s_SnapshotAdvRegion       = s_SelectedAdvRegion;
    s_SnapshotAdvPort         = s_SelectedAdvPort;
    s_SnapshotAdvResIdx       = s_SelectedAdvResIdx;
    s_SnapshotAdvAspect       = s_SelectedAdvAspect;

    WUPSConfigCategory root = WUPSConfigCategory(rootHandle);
    try {
        root.add(WUPSConfigItemMultipleValues::CreateFromValue("std_res", "Standard Resolution", (uint32_t) STD_RES_1080P, s_SelectedStdRes, s_StdResolutionsList, stdResChanged));
        root.add(WUPSConfigItemMultipleValues::CreateFromValue("rgb_mode", "Color Range Mode", (uint32_t) RGB_STARTUP_ENABLED, s_SelectedRGB, s_RGBStartupList, rgbStartupChanged));
        root.add(WUPSConfigItemMultipleValues::CreateFromValue("vwii_mode", "vWii Mode", (uint32_t) VWII_MODE_FULL_RGB, s_SelectedVwiiMode, s_VwiiModeList, vwiiModeChanged));
        root.add(WUPSConfigItemMultipleValues::CreateFromValue("config_mode", "Mode Selector", (uint32_t) MODE_STANDARD, s_SelectedConfigMode, s_ConfigModeList, configModeChanged));
        root.add(WUPSConfigItemMultipleValues::CreateFromValue("autoboot_reg_init", "Autoboot", (uint32_t) AUTOBOOT_REGINIT_ENABLED, s_SelectedAutobootRegInit, s_AutobootRegInitList, autobootRegInitChanged));

        WUPSConfigCategory vmcCategory = WUPSConfigCategory::Create("Video Mode Changer");
        vmcCategory.add(WUPSConfigItemMultipleValues::CreateFromValue("vmc_region", "Video Region", (uint32_t) 1, s_SelectedAdvRegion, s_AdvRegionList, advRegionChanged));
        vmcCategory.add(WUPSConfigItemMultipleValues::CreateFromValue("vmc_port", "Output Port", (uint32_t) 3, s_SelectedAdvPort, s_AdvPortList, advPortChanged));
        vmcCategory.add(WUPSConfigItemMultipleValues::CreateFromValue("vmc_res", "Resolution & Refresh Rate", (uint32_t) 11, s_SelectedAdvResIdx, s_AdvResValuePairs, advResChanged));
        vmcCategory.add(WUPSConfigItemMultipleValues::CreateFromValue("vmc_aspect", "Aspect Ratio", (uint32_t) 1, s_SelectedAdvAspect, s_AdvAspectList, advAspectChanged));
        root.add(std::move(vmcCategory));
    } catch (std::exception &) {
        s_ConfigMenuOpen.store(false);
        return WUPSCONFIG_API_CALLBACK_RESULT_ERROR;
    }
    return WUPSCONFIG_API_CALLBACK_RESULT_SUCCESS;
}

void ConfigMenuClosedCallback() {
    bool stdChanged  = (s_SelectedStdRes != s_SnapshotStdRes);
    bool rgbChanged  = (s_SelectedRGB != s_SnapshotRGB);
    bool modeChanged = (s_SelectedConfigMode != s_SnapshotConfigMode);
    bool advChanged  = (s_SelectedAdvRegion != s_SnapshotAdvRegion) ||
                       (s_SelectedAdvPort != s_SnapshotAdvPort) ||
                       (s_SelectedAdvResIdx != s_SnapshotAdvResIdx) ||
                       (s_SelectedAdvAspect != s_SnapshotAdvAspect);

    bool activeVideoChanged = rgbChanged || modeChanged ||
                              (s_SelectedConfigMode == MODE_STANDARD && stdChanged) ||
                              (s_SelectedConfigMode == MODE_VIDEO_MODE_CHANGER && advChanged);

    bool vwiiChanged   = (s_SelectedVwiiMode != s_SnapshotVwiiMode);
    bool configChanged = (s_SelectedAutobootRegInit != s_SnapshotAutobootRegInit) ||
                         stdChanged || rgbChanged || modeChanged || advChanged || vwiiChanged;

    if (configChanged) {
        SaveConfig();
        if (activeVideoChanged) {
            CleanupAutobootThread();
            s_ColdBootExecuted.store(true);
            s_ConfigMenuOpen.store(false);
            ApplyVideoSettingsDirect(true);
            return;
        } else if (vwiiChanged) {
            // Update vWii patches (tve.rpl + dc.rpl) without resetting the Wii U Menu HDMI signal
            ApplyVideoSettingsDirect(false);
        }
    }

    s_ConfigMenuOpen.store(false);
}

INITIALIZE_PLUGIN() {
    OSInitMutex(&s_PatchMutex);
    LOG_INIT();
    LOG_I("Full RGB TV plugin initialized (v1.0.0).");

    BuildAdvResValuePairs();
    LoadConfig();

    s_ColdBootExecuted.store(false);
    s_ConfigMenuOpen.store(false);
    s_InApplyVideoSettings.store(false);
    s_AppGen.store(0);

    bool enableRGB = (s_SelectedRGB == RGB_STARTUP_ENABLED);
    PatchTVEFullRGBHardware(enableRGB, s_SelectedVwiiMode);

    WUPSConfigAPIOptionsV1 configOptions = {};
    configOptions.name                   = "Full RGB TV";
    WUPSConfigAPI_Init(configOptions, ConfigMenuOpenedCallback, ConfigMenuClosedCallback);
}

DEINITIALIZE_PLUGIN() {
    CleanupAutobootThread();
    LOG_DEINIT();
}

ON_APPLICATION_START() {
    LOG_INIT();
    uint32_t curGen = s_AppGen.fetch_add(1) + 1;
    (void) curGen;

    s_TVEColorModeVarAddr = 0;
    s_TVEStatePtrAddr     = 0;
    s_TVEForceRGBVarAddr  = 0;

    LOG_I("ON_APPLICATION_START (titleId=%016" PRIX64 ", gen=%u)", OSGetTitleID(), curGen);

    bool enableRGB = (s_SelectedRGB == RGB_STARTUP_ENABLED);
    PatchTVEFullRGBHardware(enableRGB, s_SelectedVwiiMode);
    LogTVEState("ON_APP_START");

    if (IsWiiUMenuTitle()) {
        uint32_t state          = GetTVEState();
        bool     alreadyFullAVI = (state != 0) && ((DirectRead8(state + 0xA6) & 0x08) != 0);
        bool     needAutoboot   = (s_SelectedAutobootRegInit == AUTOBOOT_REGINIT_ENABLED) &&
                                  ((enableRGB && !alreadyFullAVI) || (s_SelectedConfigMode == MODE_VIDEO_MODE_CHANGER));

        if (needAutoboot && !s_ColdBootExecuted.load()) {
            CleanupAutobootThread();
            s_AutobootStack = static_cast<uint8_t *>(memalign(32, AUTOBOOT_STACK_SIZE));
            if (s_AutobootStack) {
                s_AutobootCancelled.store(false);
                LOG_I("Starting Autoboot thread (gen=%u)...", curGen);
                BOOL created = OSCreateThread(
                    &s_AutobootThread, AutobootThreadEntry, 0, nullptr,
                    s_AutobootStack + AUTOBOOT_STACK_SIZE,
                    AUTOBOOT_STACK_SIZE, 16, OS_THREAD_ATTRIB_AFFINITY_CPU2
                );
                if (created) {
                    s_AutobootThreadCreated = true;
                    OSResumeThread(&s_AutobootThread);
                } else {
                    free(s_AutobootStack);
                    s_AutobootStack = nullptr;
                }
            }
        } else {
            LOG_I("Autoboot skipped (already applied or disabled).");
        }
    } else {
        // Do not lock s_ColdBootExecuted before reaching the Wii U Menu
        // (on Aroma boot, ON_APPLICATION_START first runs on the boot/Health & Safety title)
        LOG_I("Non-Menu title detected: waiting for Wii U Menu for Autoboot.");
    }
}

ON_APPLICATION_ENDS() {
    uint32_t curGen = s_AppGen.fetch_add(1) + 1;
    (void) curGen;
    CleanupAutobootThread();
    LOG_I("ON_APPLICATION_ENDS (gen=%u)", curGen);
}

// Intercept runtime resolution changes from external plugins/apps (e.g. WiiVCLaunch / Boot2vWii
// forcing 480p right before CMPTLaunchMenu / CMPTLaunchTitle / CMPTExPrepareLaunch).
static inline bool ShouldInterceptAVMHook() {
    return !s_InApplyVideoSettings.load() &&
           (s_SelectedRGB == RGB_STARTUP_ENABLED) &&
           (s_SelectedVwiiMode == VWII_MODE_FULL_RGB);
}

DECL_FUNCTION(int32_t, AVMSetTVScanResolution, AVMTvResolution res) {
    if (!ShouldInterceptAVMHook()) {
        return real_AVMSetTVScanResolution(res);
    }
    bool isSD = IsSDResolution(res);
    LOG_I("Hook AVMSetTVScanResolution(res=%d, sd=%d)", static_cast<int>(res), isSD ? 1 : 0);
    PatchTVEFullRGBHardware(true, VWII_MODE_FULL_RGB, isSD ? 1 : 0);

    int32_t rc = real_AVMSetTVScanResolution(res);
    if (rc != 0) {
        PatchTVEFullRGBHardware(true, VWII_MODE_FULL_RGB, -1);
    }
    return rc;
}

DECL_FUNCTION(int32_t, AVMSetTVOutPort, TVEPort port, AVMTvResolution res) {
    if (!ShouldInterceptAVMHook()) {
        return real_AVMSetTVOutPort(port, res);
    }
    bool isSD = IsSDResolution(res);
    LOG_I("Hook AVMSetTVOutPort(port=%d, res=%d, sd=%d)", static_cast<int>(port), static_cast<int>(res), isSD ? 1 : 0);
    PatchTVEFullRGBHardware(true, VWII_MODE_FULL_RGB, isSD ? 1 : 0);

    int32_t rc = real_AVMSetTVOutPort(port, res);
    if (rc != 0) {
        PatchTVEFullRGBHardware(true, VWII_MODE_FULL_RGB, -1);
    }
    return rc;
}

DECL_FUNCTION(int32_t, AVMSetTVVideoRegion, AVMTvVideoRegion region, TVEPort port, AVMTvResolution res) {
    if (!ShouldInterceptAVMHook()) {
        return real_AVMSetTVVideoRegion(region, port, res);
    }
    bool isSD = IsSDResolution(res);
    LOG_I("Hook AVMSetTVVideoRegion(reg=%d, port=%d, res=%d, sd=%d)",
          static_cast<int>(region), static_cast<int>(port), static_cast<int>(res), isSD ? 1 : 0);
    PatchTVEFullRGBHardware(true, VWII_MODE_FULL_RGB, isSD ? 1 : 0);

    int32_t rc = real_AVMSetTVVideoRegion(region, port, res);
    if (rc != 0) {
        PatchTVEFullRGBHardware(true, VWII_MODE_FULL_RGB, -1);
    }
    return rc;
}

WUPS_MUST_REPLACE(AVMSetTVScanResolution, WUPS_LOADER_LIBRARY_AVM, AVMSetTVScanResolution);
WUPS_MUST_REPLACE(AVMSetTVOutPort, WUPS_LOADER_LIBRARY_AVM, AVMSetTVOutPort);
WUPS_MUST_REPLACE(AVMSetTVVideoRegion, WUPS_LOADER_LIBRARY_AVM, AVMSetTVVideoRegion);