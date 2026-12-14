// ============================================================================
// Trails of Cold Steel IV - Character Face HBAO+ & MSAA Ground Fix (dxgi.dll)
// ============================================================================
// 1. Face HBAO+ Fix: Eliminates HBAO+ depth-derivative & horizon-cone smudging
//    on character faces, mouths, and eyeballs (including 8x MSAA + TSSAA)
//    while keeping 100% of HBAO+ shading intact on hair, clothes, and world.
// 2. MSAA Ground Fix: Fixes CS4 PC postfx.fx's MSAA_DEPTH (+0.5, +0.5) pixel-
//    shift bug and single-sample depth comparison in Texture2DMS PostFX passes
//    that caused sweeping dark ground bands at grazing camera angles with MSAA.
// 3. Mouse Camera Fix (optional): Eliminates stick deadzone, frametime jitter,
//    coasting inertia, and orbit follow-spring lag on mouse look.
// ============================================================================

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <atomic>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// ----------------------------------------------------------------------------
// Configuration & Globals
// ----------------------------------------------------------------------------
struct Config {
    bool     enabled             = true;
    float    maskStrength        = 1.0f;
    float    depthEpsilon        = 0.000004f;
    int      edgeDilatePixels    = 0;
    float    dilateDepthEps      = 0.00012f;
    bool     maskEyes              = true;
    bool     maskFaceParts         = true;
    bool     msaaGroundFix         = true;  // Fixes postfx.fx MSAA_DEPTH (+0.5) shift & glare depth-occlusion blackout bands
    bool     msaaFixAllPostFxDepth = true;  // Also fixes (+0.5) MSAA_DEPTH shift in HBAO fade, godrays, DoF, SSR, motion blur
    bool     mouseCamFix           = false; // OFF by default (vanilla behavior)
    bool     mouseNoInertia        = true;
    bool     mouseNoSmoothing      = true;  // Replaces 0x1E9350 follow-spring on mouse orbit with smooth zero-drift SLERP
    float    mouseRotationSmoothMs = 10.0f; // Orbit micro-smoothing in ms (0 = raw 0ms instant, 8-15 = butter-smooth 240Hz w/ zero drift)
    float    mouseYawScale         = 2.5f;
    float    mousePitchScale       = 2.0f;
    int      toggleKey             = VK_F10; // 0x79
    int      msaaGroundToggleKey   = VK_F9;  // 0x78
    int      mouseCamToggleKey     = VK_F8;  // 0x77
    int      reloadIniKey          = VK_F11; // 0x7A
    bool     toggleBeep            = true;
    bool     logging               = true;
    bool     visualizeMask         = false;
};

static Config  g_cfg;
static wchar_t g_dllDir[MAX_PATH]  = {};
static wchar_t g_iniPath[MAX_PATH] = {};
static wchar_t g_logPath[MAX_PATH] = {};
static SRWLOCK g_logLock           = SRWLOCK_INIT;

static void LogMsg(const char* fmt, ...) {
    if (!g_cfg.logging || g_logPath[0] == 0) return;
    AcquireSRWLockExclusive(&g_logLock);
    FILE* f = _wfopen(g_logPath, L"a");
    if (f) {
        SYSTEMTIME st;
        GetLocalTime(&st);
        fprintf(f, "[%02d:%02d:%02d.%03d] ", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
        va_list ap;
        va_start(ap, fmt);
        vfprintf(f, fmt, ap);
        va_end(ap);
        fprintf(f, "\n");
        fclose(f);
    }
    ReleaseSRWLockExclusive(&g_logLock);
}

static float ReadIniFloat(const wchar_t* section, const wchar_t* key, float defVal) {
    wchar_t buf[64] = {};
    wchar_t defBuf[64] = {};
    swprintf(defBuf, 64, L"%.7f", defVal);
    GetPrivateProfileStringW(section, key, defBuf, buf, 63, g_iniPath);
    wchar_t* endPtr = nullptr;
    float v = wcstof(buf, &endPtr);
    return (endPtr != buf) ? v : defVal;
}

static int ReadIniInt(const wchar_t* section, const wchar_t* key, int defVal) {
    wchar_t buf[64] = {};
    wchar_t defBuf[64] = {};
    swprintf(defBuf, 64, L"%d", defVal);
    GetPrivateProfileStringW(section, key, defBuf, buf, 63, g_iniPath);
    wchar_t* endPtr = nullptr;
    long v = wcstol(buf, &endPtr, 0); // supports both decimal and 0x hex
    return (endPtr != buf) ? (int)v : defVal;
}

static void LoadConfig() {
    if (g_iniPath[0] == 0) return;
    g_cfg.enabled          = ReadIniInt(L"HBAOFaceFix", L"Enabled", 1) != 0;
    g_cfg.maskStrength     = ReadIniFloat(L"HBAOFaceFix", L"MaskStrength", 1.0f);
    if (g_cfg.maskStrength < 0.0f) g_cfg.maskStrength = 0.0f;
    if (g_cfg.maskStrength > 1.0f) g_cfg.maskStrength = 1.0f;
    g_cfg.depthEpsilon     = ReadIniFloat(L"HBAOFaceFix", L"DepthEpsilon", 0.000004f);
    g_cfg.edgeDilatePixels = ReadIniInt(L"HBAOFaceFix", L"EdgeDilatePixels", 0);
    if (g_cfg.edgeDilatePixels < 0) g_cfg.edgeDilatePixels = 0;
    if (g_cfg.edgeDilatePixels > 2) g_cfg.edgeDilatePixels = 2;
    g_cfg.dilateDepthEps   = ReadIniFloat(L"HBAOFaceFix", L"DilateDepthEpsilon", 0.00012f);
    g_cfg.maskEyes              = ReadIniInt(L"HBAOFaceFix", L"MaskEyes", 1) != 0;
    g_cfg.maskFaceParts         = ReadIniInt(L"HBAOFaceFix", L"MaskFaceParts", 1) != 0;

    g_cfg.msaaGroundFix         = ReadIniInt(L"MsaaGroundFix", L"Enabled", 1) != 0;
    g_cfg.msaaFixAllPostFxDepth = ReadIniInt(L"MsaaGroundFix", L"FixAllPostFxMsaaDepth", 1) != 0;

    g_cfg.mouseCamFix           = ReadIniInt(L"MouseCameraFix", L"Enabled", 0) != 0;
    g_cfg.mouseNoInertia        = ReadIniInt(L"MouseCameraFix", L"RemoveInertia", 1) != 0;
    g_cfg.mouseNoSmoothing      = ReadIniInt(L"MouseCameraFix", L"RemoveSmoothing", 1) != 0;
    g_cfg.mouseRotationSmoothMs = ReadIniFloat(L"MouseCameraFix", L"RotationSmoothMs", 10.0f);
    if (g_cfg.mouseRotationSmoothMs < 0.0f)   g_cfg.mouseRotationSmoothMs = 0.0f;
    if (g_cfg.mouseRotationSmoothMs > 100.0f) g_cfg.mouseRotationSmoothMs = 100.0f;
    g_cfg.mouseYawScale         = ReadIniFloat(L"MouseCameraFix", L"YawScale", 2.5f);
    if (g_cfg.mouseYawScale < 0.1f) g_cfg.mouseYawScale = 0.1f;
    if (g_cfg.mouseYawScale > 20.0f) g_cfg.mouseYawScale = 20.0f;
    g_cfg.mousePitchScale     = ReadIniFloat(L"MouseCameraFix", L"PitchScale", 2.0f);
    if (g_cfg.mousePitchScale < 0.1f) g_cfg.mousePitchScale = 0.1f;
    if (g_cfg.mousePitchScale > 20.0f) g_cfg.mousePitchScale = 20.0f;

    g_cfg.toggleKey           = ReadIniInt(L"Hotkeys", L"ToggleKey", VK_F10);
    g_cfg.msaaGroundToggleKey = ReadIniInt(L"Hotkeys", L"MsaaGroundToggleKey", VK_F9);
    g_cfg.mouseCamToggleKey   = ReadIniInt(L"Hotkeys", L"MouseCamToggleKey", VK_F8);
    g_cfg.reloadIniKey        = ReadIniInt(L"Hotkeys", L"ReloadIniKey", VK_F11);
    g_cfg.toggleBeep          = ReadIniInt(L"Hotkeys", L"ToggleBeep", 1) != 0;

    g_cfg.logging           = ReadIniInt(L"Debug", L"Logging", 1) != 0;
    g_cfg.visualizeMask     = ReadIniInt(L"Debug", L"VisualizeMask", 0) != 0;
}

static DWORD WINAPI BeepThreadProc(LPVOID param) {
    DWORD freq = (DWORD)(uintptr_t)param;
    Beep(freq, 45);
    return 0;
}

static void PlayAsyncBeep(DWORD freq) {
    if (!g_cfg.toggleBeep) return;
    HANDLE h = CreateThread(nullptr, 0, BeepThreadProc, (LPVOID)(uintptr_t)freq, 0, nullptr);
    if (h) CloseHandle(h);
}

// ----------------------------------------------------------------------------
// System32 dxgi.dll Proxy Forwarding (All 20 Windows 10/11 DXGI Exports)
// ----------------------------------------------------------------------------
enum DxgiExportSlot {
    SLOT_ApplyCompatResolutionQuirking = 0,
    SLOT_CompatString,
    SLOT_CompatValue,
    SLOT_CreateDXGIFactory,
    SLOT_CreateDXGIFactory1,
    SLOT_CreateDXGIFactory2,
    SLOT_DXGID3D10CreateDevice,
    SLOT_DXGID3D10CreateLayeredDevice,
    SLOT_DXGID3D10GetLayeredDeviceSize,
    SLOT_DXGID3D10RegisterLayers,
    SLOT_DXGIDeclareAdapterRemovalSupport,
    SLOT_DXGIDisableVBlankVirtualization,
    SLOT_DXGIDumpJournal,
    SLOT_DXGIGetDebugInterface1,
    SLOT_DXGIReportAdapterConfiguration,
    SLOT_PIXBeginCapture,
    SLOT_PIXEndCapture,
    SLOT_PIXGetCaptureState,
    SLOT_SetAppCompatStringPointer,
    SLOT_UpdateHMDEmulationStatus,
    SLOT_COUNT
};

static const char* const kDxgiExportNames[SLOT_COUNT] = {
    "ApplyCompatResolutionQuirking",
    "CompatString",
    "CompatValue",
    "CreateDXGIFactory",
    "CreateDXGIFactory1",
    "CreateDXGIFactory2",
    "DXGID3D10CreateDevice",
    "DXGID3D10CreateLayeredDevice",
    "DXGID3D10GetLayeredDeviceSize",
    "DXGID3D10RegisterLayers",
    "DXGIDeclareAdapterRemovalSupport",
    "DXGIDisableVBlankVirtualization",
    "DXGIDumpJournal",
    "DXGIGetDebugInterface1",
    "DXGIReportAdapterConfiguration",
    "PIXBeginCapture",
    "PIXEndCapture",
    "PIXGetCaptureState",
    "SetAppCompatStringPointer",
    "UpdateHMDEmulationStatus"
};

extern "C" {
    void* g_dxgiProcs[SLOT_COUNT] = {};
}

static HMODULE   g_sysDxgiMod = nullptr;
static INIT_ONCE g_dxgiInitOnce = INIT_ONCE_STATIC_INIT;

static void InstallExeIatHooks();

static BOOL CALLBACK InitSystemDxgiCallback(PINIT_ONCE, PVOID, PVOID*) {
    wchar_t sysDir[MAX_PATH] = {};
    GetSystemDirectoryW(sysDir, MAX_PATH);
    wchar_t fullPath[MAX_PATH] = {};
    swprintf(fullPath, MAX_PATH, L"%s\\dxgi.dll", sysDir);
    g_sysDxgiMod = LoadLibraryW(fullPath);
    if (g_sysDxgiMod) {
        for (int i = 0; i < SLOT_COUNT; ++i) {
            g_dxgiProcs[i] = (void*)GetProcAddress(g_sysDxgiMod, kDxgiExportNames[i]);
        }
        LogMsg("Loaded system dxgi.dll from %ls", fullPath);
    } else {
        LogMsg("ERROR: Failed to load system dxgi.dll from %ls (err=%lu)", fullPath, GetLastError());
    }
    InstallExeIatHooks();
    return TRUE;
}

extern "C" void EnsureSystemDxgi() {
    InitOnceExecuteOnce(&g_dxgiInitOnce, InitSystemDxgiCallback, nullptr, nullptr);
}

using PFN_CreateDXGIFactory  = HRESULT(WINAPI*)(REFIID, void**);
using PFN_CreateDXGIFactory1 = HRESULT(WINAPI*)(REFIID, void**);
using PFN_CreateDXGIFactory2 = HRESULT(WINAPI*)(UINT, REFIID, void**);
using PFN_DXGIGetDebugInterface1 = HRESULT(WINAPI*)(UINT, REFIID, void**);
using PFN_DXGIDeclareAdapterRemovalSupport = HRESULT(WINAPI*)();

extern "C" HRESULT WINAPI CreateDXGIFactory(REFIID riid, void** ppFactory) {
    EnsureSystemDxgi();
    auto fn = (PFN_CreateDXGIFactory)g_dxgiProcs[SLOT_CreateDXGIFactory];
    return fn ? fn(riid, ppFactory) : E_FAIL;
}

extern "C" HRESULT WINAPI CreateDXGIFactory1(REFIID riid, void** ppFactory) {
    EnsureSystemDxgi();
    auto fn = (PFN_CreateDXGIFactory1)g_dxgiProcs[SLOT_CreateDXGIFactory1];
    return fn ? fn(riid, ppFactory) : E_FAIL;
}

extern "C" HRESULT WINAPI CreateDXGIFactory2(UINT Flags, REFIID riid, void** ppFactory) {
    EnsureSystemDxgi();
    auto fn = (PFN_CreateDXGIFactory2)g_dxgiProcs[SLOT_CreateDXGIFactory2];
    return fn ? fn(Flags, riid, ppFactory) : E_FAIL;
}

extern "C" HRESULT WINAPI DXGIGetDebugInterface1(UINT Flags, REFIID riid, void** pDebug) {
    EnsureSystemDxgi();
    auto fn = (PFN_DXGIGetDebugInterface1)g_dxgiProcs[SLOT_DXGIGetDebugInterface1];
    return fn ? fn(Flags, riid, pDebug) : E_NOINTERFACE;
}

extern "C" HRESULT WINAPI DXGIDeclareAdapterRemovalSupport() {
    EnsureSystemDxgi();
    auto fn = (PFN_DXGIDeclareAdapterRemovalSupport)g_dxgiProcs[SLOT_DXGIDeclareAdapterRemovalSupport];
    return fn ? fn() : S_OK;
}

#define DEFINE_DXGI_PASSTHROUGH(exportName, slotIdx) \
extern "C" __attribute__((naked)) void exportName() { \
    __asm__ __volatile__( \
        "movq g_dxgiProcs+" #slotIdx "*8(%%rip), %%rax\n\t" \
        "testq %%rax, %%rax\n\t" \
        "jz 1f\n\t" \
        "jmpq *%%rax\n\t" \
        "1:\n\t" \
        "subq $40, %%rsp\n\t" \
        "movq %%rcx, 48(%%rsp)\n\t" \
        "movq %%rdx, 56(%%rsp)\n\t" \
        "movq %%r8,  64(%%rsp)\n\t" \
        "movq %%r9,  72(%%rsp)\n\t" \
        "call EnsureSystemDxgi\n\t" \
        "movq 48(%%rsp), %%rcx\n\t" \
        "movq 56(%%rsp), %%rdx\n\t" \
        "movq 64(%%rsp), %%r8\n\t" \
        "movq 72(%%rsp), %%r9\n\t" \
        "addq $40, %%rsp\n\t" \
        "movq g_dxgiProcs+" #slotIdx "*8(%%rip), %%rax\n\t" \
        "testq %%rax, %%rax\n\t" \
        "jz 2f\n\t" \
        "jmpq *%%rax\n\t" \
        "2:\n\t" \
        "xorl %%eax, %%eax\n\t" \
        "retq\n\t" \
        ::: "memory" \
    ); \
}

DEFINE_DXGI_PASSTHROUGH(ApplyCompatResolutionQuirking, 0)
DEFINE_DXGI_PASSTHROUGH(CompatString, 1)
DEFINE_DXGI_PASSTHROUGH(CompatValue, 2)
DEFINE_DXGI_PASSTHROUGH(DXGID3D10CreateDevice, 6)
DEFINE_DXGI_PASSTHROUGH(DXGID3D10CreateLayeredDevice, 7)
DEFINE_DXGI_PASSTHROUGH(DXGID3D10GetLayeredDeviceSize, 8)
DEFINE_DXGI_PASSTHROUGH(DXGID3D10RegisterLayers, 9)
DEFINE_DXGI_PASSTHROUGH(DXGIDisableVBlankVirtualization, 11)
DEFINE_DXGI_PASSTHROUGH(DXGIDumpJournal, 12)
DEFINE_DXGI_PASSTHROUGH(DXGIReportAdapterConfiguration, 14)
DEFINE_DXGI_PASSTHROUGH(PIXBeginCapture, 15)
DEFINE_DXGI_PASSTHROUGH(PIXEndCapture, 16)
DEFINE_DXGI_PASSTHROUGH(PIXGetCaptureState, 17)
DEFINE_DXGI_PASSTHROUGH(SetAppCompatStringPointer, 18)
DEFINE_DXGI_PASSTHROUGH(UpdateHMDEmulationStatus, 19)

// ----------------------------------------------------------------------------
// Shadow ID3D11DeviceContext Vtable (256 Dynamic Forwarding Thunks)
// ----------------------------------------------------------------------------
// On Windows 10/11 + NVIDIA UMD (nvwgf2umx.dll), ID3D11DeviceContext::lpVtbl
// points to an embedded mutable dispatch array at (pCtx + 8) whose entries are
// overwritten in-place on every Flush() and Present() (amortized / fast-path
// switching). Redirecting *(void***)pCtx to g_shadowCtxVtbl while forwarding
// through g_origCtxVtbl[slot] preserves 100% of driver fast-path transitions
// while keeping our draw/state hooks permanently active across all frames!
extern "C" {
    void** g_origCtxVtbl = nullptr;
}

#define DEFINE_CTX_THUNK(idx) \
extern "C" __attribute__((naked)) void CtxThunk_##idx() { \
    __asm__ __volatile__( \
        "movq g_origCtxVtbl(%%rip), %%rax\n\t" \
        "movq " #idx "*8(%%rax), %%rax\n\t" \
        "jmpq *%%rax\n\t" \
        ::: "memory" \
    ); \
}

#define DEFINE_CTX_THUNK_16(base) \
    DEFINE_CTX_THUNK(base##0) DEFINE_CTX_THUNK(base##1) DEFINE_CTX_THUNK(base##2) DEFINE_CTX_THUNK(base##3) \
    DEFINE_CTX_THUNK(base##4) DEFINE_CTX_THUNK(base##5) DEFINE_CTX_THUNK(base##6) DEFINE_CTX_THUNK(base##7) \
    DEFINE_CTX_THUNK(base##8) DEFINE_CTX_THUNK(base##9) DEFINE_CTX_THUNK(base##A) DEFINE_CTX_THUNK(base##B) \
    DEFINE_CTX_THUNK(base##C) DEFINE_CTX_THUNK(base##D) DEFINE_CTX_THUNK(base##E) DEFINE_CTX_THUNK(base##F)

DEFINE_CTX_THUNK_16(0x0)
DEFINE_CTX_THUNK_16(0x1)
DEFINE_CTX_THUNK_16(0x2)
DEFINE_CTX_THUNK_16(0x3)
DEFINE_CTX_THUNK_16(0x4)
DEFINE_CTX_THUNK_16(0x5)
DEFINE_CTX_THUNK_16(0x6)
DEFINE_CTX_THUNK_16(0x7)
DEFINE_CTX_THUNK_16(0x8)
DEFINE_CTX_THUNK_16(0x9)
DEFINE_CTX_THUNK_16(0xA)
DEFINE_CTX_THUNK_16(0xB)
DEFINE_CTX_THUNK_16(0xC)
DEFINE_CTX_THUNK_16(0xD)
DEFINE_CTX_THUNK_16(0xE)
DEFINE_CTX_THUNK_16(0xF)

#define CTX_THUNK_PTR_16(base) \
    (void*)&CtxThunk_##base##0, (void*)&CtxThunk_##base##1, (void*)&CtxThunk_##base##2, (void*)&CtxThunk_##base##3, \
    (void*)&CtxThunk_##base##4, (void*)&CtxThunk_##base##5, (void*)&CtxThunk_##base##6, (void*)&CtxThunk_##base##7, \
    (void*)&CtxThunk_##base##8, (void*)&CtxThunk_##base##9, (void*)&CtxThunk_##base##A, (void*)&CtxThunk_##base##B, \
    (void*)&CtxThunk_##base##C, (void*)&CtxThunk_##base##D, (void*)&CtxThunk_##base##E, (void*)&CtxThunk_##base##F

static void* g_shadowCtxVtbl[256] = {
    CTX_THUNK_PTR_16(0x0), CTX_THUNK_PTR_16(0x1), CTX_THUNK_PTR_16(0x2), CTX_THUNK_PTR_16(0x3),
    CTX_THUNK_PTR_16(0x4), CTX_THUNK_PTR_16(0x5), CTX_THUNK_PTR_16(0x6), CTX_THUNK_PTR_16(0x7),
    CTX_THUNK_PTR_16(0x8), CTX_THUNK_PTR_16(0x9), CTX_THUNK_PTR_16(0xA), CTX_THUNK_PTR_16(0xB),
    CTX_THUNK_PTR_16(0xC), CTX_THUNK_PTR_16(0xD), CTX_THUNK_PTR_16(0xE), CTX_THUNK_PTR_16(0xF)
};

// ----------------------------------------------------------------------------
// Character Texture & Pixel Shader Reflection Tracking (Thread-Safe)
// ----------------------------------------------------------------------------
// Exact FNV1a-64 hashes of first 1024 bytes of Mip 0 in CS4 assets.pka (11,372 packages audited):
static constexpr uint64_t HASH_DLIGHT_SKIN_CONV    = 0x6E8A824949D77969ULL; // 512x16  BC7
static constexpr uint64_t HASH_DLIGHT_SKIN_BC1     = 0x43765C0E18883EF9ULL; // 512x16  BC1
static constexpr uint64_t HASH_DLIGHT_CONV         = 0x19D39F3FC7E78A80ULL; // 256x8   BC7 (Ennea & Theresia face ramp)
static constexpr uint64_t HASH_ENNEA_FACE_DIFF     = 0xBBEA58A059203757ULL; // 512x512 BC7 (Ennea C_CHR039 chr039_00_conv.dds)
static constexpr uint64_t HASH_THERESIA_FACE_DIFF  = 0x7C1E9E2B4B2E7746ULL; // 512x512 BC7 (Theresia C_CHR737 chr737_00_conv.dds)
static constexpr uint64_t HASH_EYES_SPHERE_CONV    = 0xDF9BCEAC149B6609ULL; // 128x128 BC7 (eyes_sphere_conv.dds)
static constexpr uint64_t HASH_EYES_SPHERE_BC1     = 0x722814B15B79E7EBULL; // 128x128 BC1 (eyes_sphere.dds / Olivier chr990_01s.dds)
static constexpr uint64_t HASH_EYES_SPHERE_ALT128  = 0x48F540CEF02AA399ULL; // 128x128 BC7 (chr418_eyes_a_conv.dds etc.)
static constexpr uint64_t HASH_EYES_SPHERE_MCBURN  = 0x3D2DF3F8DB1E13C5ULL; // 64x64   BC7 (Demon McBurn C_CHR195 chr195_eyes2_a_conv.dds)

static uint64_t Fnv1a64(const void* data, size_t len) {
    const uint8_t* p = (const uint8_t*)data;
    uint64_t h = 14695981039346656037ULL;
    for (size_t i = 0; i < len; ++i) {
        h ^= p[i];
        h *= 1099511628211ULL;
    }
    return h;
}

struct PsBindInfo {
    int8_t cartoonSlot     = -1; // CartoonMapSampler
    int8_t sphereSlot      = -1; // SphereMapSampler
    int8_t normalSlot      = -1; // NormalMapSampler
    int8_t cubeSlot        = -1; // CubeMapSampler
    int8_t diffuseSlot     = -1; // DiffuseMapSampler
    bool   hasDepthTexMS   = false; // Any Texture2DMS SRV (MSAA_DEPTH)
    bool   hasFocusBuf     = false; // FocusBuffer (resolved MRT2 24-bit depth)
    bool   isFinalPostFx   = false; // ColorBuffer + GlareBuffer + FilterTexture
    bool   relevant        = false;
    char   texSummary[160] = {};
};

static SRWLOCK g_assetLock = SRWLOCK_INIT;
static std::unordered_set<ID3D11Resource*>           g_skinRampTex;
static std::unordered_set<ID3D11Resource*>           g_eyeSphereTex;
static std::unordered_set<ID3D11Resource*>           g_dlightConvTex;
static std::unordered_set<ID3D11Resource*>           g_enneaFaceDiffTex;
static std::unordered_set<ID3D11ShaderResourceView*> g_skinRampSRVs;
static std::unordered_set<ID3D11ShaderResourceView*> g_eyeSphereSRVs;
static std::unordered_set<ID3D11ShaderResourceView*> g_dlightConvSRVs;
static std::unordered_set<ID3D11ShaderResourceView*> g_enneaFaceDiffSRVs;

static SRWLOCK g_psLock = SRWLOCK_INIT;
static std::unordered_map<ID3D11PixelShader*, PsBindInfo>         g_psMap;
static std::unordered_map<ID3D11PixelShader*, ID3D11PixelShader*> g_msaaGlareFixPs;
static std::unordered_map<ID3D11PixelShader*, ID3D11PixelShader*> g_msaaDepthShiftPs;
static std::atomic<uint32_t> g_psEpoch{1};
static std::atomic<uint32_t> g_statCartoonPsCount{0};
static std::atomic<uint32_t> g_statSkinSrvCount{0};
static std::atomic<uint32_t> g_statMsaaGlarePsCount{0};
static std::atomic<uint32_t> g_statMsaaDepthShiftPsCount{0};

// Parse DXBC -> RDEF chunk to find exact bind slots for character & PostFX samplers
static PsBindInfo ParsePixelShaderRdef(const void* bytecode, size_t len) {
    PsBindInfo info;
    if (!bytecode || len < 36) return info;
    const uint8_t* b = (const uint8_t*)bytecode;
    if (memcmp(b, "DXBC", 4) != 0) return info;

    uint32_t totalSz   = *(const uint32_t*)(b + 24);
    uint32_t chunkCnt  = *(const uint32_t*)(b + 28);
    if (totalSz > len || chunkCnt > 64 || 32u + chunkCnt * 4u > len) return info;

    for (uint32_t c = 0; c < chunkCnt; ++c) {
        uint32_t cOff = *(const uint32_t*)(b + 32 + c * 4);
        if (cOff + 8 > len) continue;
        const uint8_t* cp = b + cOff;
        if (memcmp(cp, "RDEF", 4) != 0) continue;

        uint32_t cSz = *(const uint32_t*)(cp + 4);
        if (cOff + 8 + cSz > len || cSz < 28) continue;

        const uint8_t* rbase = cp + 8;
        uint32_t rbCount = *(const uint32_t*)(rbase + 8);
        uint32_t rbOff   = *(const uint32_t*)(rbase + 12);
        uint16_t shType  = *(const uint16_t*)(rbase + 18); // 0xFFFF = Pixel Shader
        if (shType != 0xFFFF || rbCount > 256) continue;
        if ((uint64_t)rbOff + (uint64_t)rbCount * 32ull > cSz) continue;

        size_t sumPos = 0;
        bool hasColorBuf = false, hasGlareBuf = false, hasFilterTex = false;
        for (uint32_t r = 0; r < rbCount; ++r) {
            const uint8_t* e = rbase + rbOff + r * 32;
            uint32_t nameOff   = *(const uint32_t*)(e + 0);
            uint32_t inputType = *(const uint32_t*)(e + 4);  // 2 = D3D_SIT_TEXTURE
            uint32_t dim       = *(const uint32_t*)(e + 12); // 6 = D3D_SRV_DIMENSION_TEXTURE2DMS
            uint32_t bindPt    = *(const uint32_t*)(e + 20); // t# register
            if (inputType != 2 || bindPt >= 16 || nameOff >= cSz) continue;

            const char* name = (const char*)(rbase + nameOff);
            size_t maxStr = cSz - nameOff;
            size_t slen = strnlen(name, maxStr);
            if (slen == maxStr) continue;

            if (dim == 6u) info.hasDepthTexMS = true;
            if (sumPos + 1 < sizeof(info.texSummary)) {
                int wrote = snprintf(info.texSummary + sumPos, sizeof(info.texSummary) - sumPos,
                                     "%st%u:%s%s", sumPos ? "," : "", bindPt, name, (dim == 6u) ? "[MS]" : "");
                if (wrote > 0) {
                    sumPos += (size_t)wrote;
                    if (sumPos >= sizeof(info.texSummary)) sumPos = sizeof(info.texSummary) - 1;
                }
            }

            if (strcmp(name, "CartoonMapSampler") == 0) {
                info.cartoonSlot = (int8_t)bindPt;
            } else if (strcmp(name, "SphereMapSampler") == 0) {
                info.sphereSlot = (int8_t)bindPt;
            } else if (strcmp(name, "NormalMapSampler") == 0) {
                info.normalSlot = (int8_t)bindPt;
            } else if (strcmp(name, "CubeMapSampler") == 0) {
                info.cubeSlot = (int8_t)bindPt;
            } else if (strcmp(name, "DiffuseMapSampler") == 0) {
                info.diffuseSlot = (int8_t)bindPt;
            } else if (strcmp(name, "FocusBuffer") == 0) {
                info.hasFocusBuf = true;
            } else if (strcmp(name, "ColorBuffer") == 0) {
                hasColorBuf = true;
            } else if (strcmp(name, "GlareBuffer") == 0) {
                hasGlareBuf = true;
            } else if (strcmp(name, "FilterTexture") == 0) {
                hasFilterTex = true;
            }
        }
        info.isFinalPostFx = (hasColorBuf && hasGlareBuf && hasFilterTex);
        break;
    }
    info.relevant = (info.cartoonSlot >= 0 || info.sphereSlot >= 0);
    return info;
}

// ----------------------------------------------------------------------------
// MSAA Grazing-Angle Ground Band Fix (postfx.fx MSAA_DEPTH Patcher & Shader)
// ----------------------------------------------------------------------------
// CS4 PC's postfx.fx MSAA_DEPTH helper samples Texture2DMS DepthBuffer using
//   DepthBuffer.Load(int2(uv * dim + 0.5), 0)
// Because uv is already at pixel center ((x + 0.5)/W, (y + 0.5)/H), adding +0.5
// truncates to (x + 1, y + 1) — shifting every MSAA PostFX depth read by (+1, +1)
// pixels (closer on terrain). In the glare/godray depth-occlusion pass (DXBC #110),
// comparing shifted/single-sample hwZ against unshifted resolved MRT2 depth (FocusBuffer)
// flips (hwZ < mrtZ) to TRUE on grazing-angle ground slopes, punching dark sweeping
// blackout bands into the glare buffer.
//
// Part A: Replaces DXBC #110 with an exact ps_5_0 shader that removes +0.5 and takes
//         max(DepthBuffer.Load(coord, s)) across all MSAA samples (2x/4x/8x), giving
//         zero false blackouts on any terrain slope while keeping true foreground occlusion.
// Part B: Patches (+0.5, +0.5) -> (0.0, 0.0) directly in DXBC bytecode for all other
//         postfx.fx MSAA_DEPTH shaders (HBAO fade, godrays, DoF, SSR, motion blur).
static inline uint32_t Md5Rol(uint32_t x, uint32_t s) {
    return (x << s) | (x >> (32u - s));
}

static void Md5TransformBlock(uint32_t state[4], const uint8_t block[64]) {
    static constexpr uint32_t kShift[64] = {
        7, 12, 17, 22,  7, 12, 17, 22,  7, 12, 17, 22,  7, 12, 17, 22,
        5,  9, 14, 20,  5,  9, 14, 20,  5,  9, 14, 20,  5,  9, 14, 20,
        4, 11, 16, 23,  4, 11, 16, 23,  4, 11, 16, 23,  4, 11, 16, 23,
        6, 10, 15, 21,  6, 10, 15, 21,  6, 10, 15, 21,  6, 10, 15, 21
    };
    static constexpr uint32_t kConst[64] = {
        0xd76aa478u, 0xe8c7b756u, 0x242070dbu, 0xc1bdceeeu,
        0xf57c0fafu, 0x4787c62au, 0xa8304613u, 0xfd469501u,
        0x698098d8u, 0x8b44f7afu, 0xffff5bb1u, 0x895cd7beu,
        0x6b901122u, 0xfd987193u, 0xa679438eu, 0x49b40821u,
        0xf61e2562u, 0xc040b340u, 0x265e5a51u, 0xe9b6c7aau,
        0xd62f105du, 0x02441453u, 0xd8a1e681u, 0xe7d3fbc8u,
        0x21e1cde6u, 0xc33707d6u, 0xf4d50d87u, 0x455a14edu,
        0xa9e3e905u, 0xfcefa3f8u, 0x676f02d9u, 0x8d2a4c8au,
        0xfffa3942u, 0x8771f681u, 0x6d9d6122u, 0xfde5380cu,
        0xa4beea44u, 0x4bdecfa9u, 0xf6bb4b60u, 0xbebfbc70u,
        0x289b7ec6u, 0xeaa127fau, 0xd4ef3085u, 0x04881d05u,
        0xd9d4d039u, 0xe6db99e5u, 0x1fa27cf8u, 0xc4ac5665u,
        0xf4292244u, 0x432aff97u, 0xab9423a7u, 0xfc93a039u,
        0x655b59c3u, 0x8f0ccc92u, 0xffeff47du, 0x85845dd1u,
        0x6fa87e4fu, 0xfe2ce6e0u, 0xa3014314u, 0x4e0811a1u,
        0xf7537e82u, 0xbd3af235u, 0x2ad7d2bbu, 0xeb86d391u
    };

    uint32_t M[16];
    memcpy(M, block, 64);

    uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
    for (uint32_t i = 0; i < 64; ++i) {
        uint32_t f, g;
        if (i < 16) {
            f = (b & c) | ((~b) & d);
            g = i;
        } else if (i < 32) {
            f = (d & b) | ((~d) & c);
            g = (5u * i + 1u) & 15u;
        } else if (i < 48) {
            f = b ^ c ^ d;
            g = (3u * i + 5u) & 15u;
        } else {
            f = c ^ (b | (~d));
            g = (7u * i) & 15u;
        }
        uint32_t tmp = d;
        d = c;
        c = b;
        b = b + Md5Rol(a + f + kConst[i] + M[g], kShift[i]);
        a = tmp;
    }
    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
}

static void ComputeDxbcMd5(const uint8_t* msg, uint32_t n, uint8_t outDigest[16]) {
    uint32_t state[4] = { 0x67452301u, 0xefcdab89u, 0x98badcfeu, 0x10325476u };
    uint32_t full = n & ~63u;
    for (uint32_t off = 0; off < full; off += 64u) {
        Md5TransformBlock(state, msg + off);
    }

    const uint8_t* rem = msg + full;
    uint32_t rlen = n - full;
    uint32_t bitLen = n * 8u;
    uint32_t dxbcWord15 = (n * 2u) | 1u;

    uint8_t blk[64] = {};
    if (rlen >= 56u) {
        memcpy(blk, rem, rlen);
        blk[rlen] = 0x80u;
        Md5TransformBlock(state, blk);

        memset(blk, 0, 64);
        memcpy(blk + 0, &bitLen, 4);
        memcpy(blk + 60, &dxbcWord15, 4);
        Md5TransformBlock(state, blk);
    } else {
        memcpy(blk + 0, &bitLen, 4);
        if (rlen > 0) memcpy(blk + 4, rem, rlen);
        blk[4 + rlen] = 0x80u;
        memcpy(blk + 60, &dxbcWord15, 4);
        Md5TransformBlock(state, blk);
    }
    memcpy(outDigest, state, 16);
}

using PFN_D3DCompile = HRESULT(WINAPI*)(
    LPCVOID pSrcData, SIZE_T SrcDataSize, LPCSTR pSourceName,
    const D3D_SHADER_MACRO* pDefines, ID3DInclude* pInclude,
    LPCSTR pEntrypoint, LPCSTR pTarget, UINT Flags1, UINT Flags2,
    ID3DBlob** ppCode, ID3DBlob** ppErrorMsgs);

static bool HasLdMsAndMrt2Unpack(const void* bytecode, size_t len) {
    if (!bytecode || len < 36) return false;
    const uint8_t* src = (const uint8_t*)bytecode;
    if (memcmp(src, "DXBC", 4) != 0) return false;

    uint32_t totalSz  = *(const uint32_t*)(src + 24);
    uint32_t chunkCnt = *(const uint32_t*)(src + 28);
    if (totalSz < 36 || totalSz > len || chunkCnt > 64 || 32u + chunkCnt * 4u > totalSz) {
        return false;
    }

    bool hasLdMs = false;
    bool has1Over256 = false;
    for (uint32_t c = 0; c < chunkCnt; ++c) {
        uint32_t cOff = *(const uint32_t*)(src + 32u + c * 4u);
        if (cOff + 8u > totalSz) continue;
        const uint8_t* cp = src + cOff;
        if (memcmp(cp, "SHEX", 4) != 0 && memcmp(cp, "SHDR", 4) != 0) continue;

        uint32_t cSz = *(const uint32_t*)(cp + 4u);
        if (cOff + 8u + cSz > totalSz || cSz < 8u) continue;

        const uint32_t* dw = (const uint32_t*)(cp + 8u);
        uint32_t ver = dw[0];
        uint32_t ndw = dw[1];
        if (((ver >> 16) & 0xFFFFu) != 0u) continue; // 0 = Pixel Shader
        if (ndw < 2u || (uint64_t)ndw * 4ull > cSz) continue;

        for (uint32_t p = 2u; p < ndw; ) {
            uint32_t tok = dw[p];
            uint32_t op  = tok & 0x7FFu;
            if (op == 0x35u) { // D3D10_SB_OPCODE_CUSTOMDATA
                if (p + 1u >= ndw) break;
                uint32_t custLen = dw[p + 1u];
                if (custLen < 2u || p + custLen > ndw) break;
                p += custLen;
                continue;
            }
            uint32_t ilen = (tok >> 24) & 0x7Fu;
            if (ilen == 0u || p + ilen > ndw) break;

            if (op == 0x2Eu) hasLdMs = true; // D3D10_SB_OPCODE_LD_MS
            for (uint32_t q = p + 1u; q < p + ilen; ++q) {
                if (dw[q] == 0x3B800000u) has1Over256 = true; // 1.0f / 256.0f
            }
            p += ilen;
        }
    }
    return hasLdMs && has1Over256;
}

static bool PatchMsaaDepthHalfPixelShift(
    const void* bytecode,
    size_t len,
    std::vector<uint8_t>& outPatched,
    uint32_t* outPatchedHits)
{
    if (outPatchedHits) *outPatchedHits = 0;
    if (!bytecode || len < 36) return false;
    const uint8_t* src = (const uint8_t*)bytecode;
    if (memcmp(src, "DXBC", 4) != 0) return false;

    uint32_t totalSz  = *(const uint32_t*)(src + 24);
    uint32_t chunkCnt = *(const uint32_t*)(src + 28);
    if (totalSz < 36 || totalSz > len || chunkCnt > 64 || 32u + chunkCnt * 4u > totalSz) {
        return false;
    }

    outPatched.assign(src, src + totalSz);
    uint8_t* b = outPatched.data();
    uint32_t hits = 0;

    for (uint32_t c = 0; c < chunkCnt; ++c) {
        uint32_t cOff = *(const uint32_t*)(b + 32u + c * 4u);
        if (cOff + 8u > totalSz) continue;
        uint8_t* cp = b + cOff;
        if (memcmp(cp, "SHEX", 4) != 0 && memcmp(cp, "SHDR", 4) != 0) continue;

        uint32_t cSz = *(const uint32_t*)(cp + 4u);
        if (cOff + 8u + cSz > totalSz || cSz < 8u) continue;

        uint32_t* dw = (uint32_t*)(cp + 8u);
        uint32_t ver = dw[0];
        uint32_t ndw = dw[1];
        if (((ver >> 16) & 0xFFFFu) != 0u) continue; // 0 = Pixel Shader
        if (ndw < 2u || (uint64_t)ndw * 4ull > cSz) continue;

        std::vector<uint32_t> offs;
        std::vector<uint32_t> ops;
        bool hasLdMs = false;
        for (uint32_t p = 2u; p < ndw; ) {
            uint32_t tok = dw[p];
            uint32_t op  = tok & 0x7FFu;
            if (op == 0x35u) {
                if (p + 1u >= ndw) break;
                uint32_t custLen = dw[p + 1u];
                if (custLen < 2u || p + custLen > ndw) break;
                p += custLen;
                continue;
            }
            uint32_t ilen = (tok >> 24) & 0x7Fu;
            if (ilen == 0u || p + ilen > ndw) break;
            if (op == 0x2Eu) hasLdMs = true;
            offs.push_back(p);
            ops.push_back(op);
            p += ilen;
        }
        if (!hasLdMs) continue;

        for (size_t k = 0; k < offs.size(); ++k) {
            if (ops[k] != 0x32u) continue; // D3D10_SB_OPCODE_MAD
            bool nearFtoi = false;
            bool nearLdMs = false;
            for (size_t m = k + 1; m < ops.size() && m <= k + 6; ++m) {
                if (ops[m] == 0x1Bu) nearFtoi = true; // D3D10_SB_OPCODE_FTOI
                if (ops[m] == 0x2Eu) nearLdMs = true; // D3D10_SB_OPCODE_LD_MS
            }
            if (!nearFtoi || !nearLdMs) continue;

            uint32_t p    = offs[k];
            uint32_t ilen = (dw[p] >> 24) & 0x7Fu;
            for (uint32_t q = p + 2u; q + 3u < p + ilen; ++q) {
                // Match 4-component IMMEDIATE32 operand l(0.5, 0.5, 0.0, 0.0) -> l(0.0, 0.0, 0.0, 0.0)
                if (dw[q - 1u] == 0x00004002u &&
                    dw[q]      == 0x3F000000u &&
                    dw[q + 1u] == 0x3F000000u &&
                    dw[q + 2u] == 0u &&
                    dw[q + 3u] == 0u)
                {
                    dw[q]      = 0u;
                    dw[q + 1u] = 0u;
                    hits++;
                    break;
                }
            }
        }
    }

    if (hits == 0) {
        outPatched.clear();
        return false;
    }

    ComputeDxbcMd5(b + 20u, totalSz - 20u, b + 4u);
    if (outPatchedHits) *outPatchedHits = hits;
    return true;
}

static const char* kFixedGlareDepthOcclusionPSCode = R"(
cbuffer Globals : register(b0) {
    float4 _pad[57];
    float4 GodrayColor;
};
SamplerState LinearClamp : register(s0);
SamplerState PointClamp  : register(s1);
Texture2D<float4>  ColorBuffer   : register(t0);
Texture2DMS<float> DepthBuffer   : register(t1);
Texture2D<float4>  GlareBuffer   : register(t2);
Texture2D<float4>  FocusBuffer   : register(t3);
Texture2D<float4>  FilterTexture : register(t4);

struct PSIn {
    float4 pos : SV_POSITION;
    float2 uv0 : TEXCOORD0;
    float2 uv7 : TEXCOORD7;
    float4 uv1 : TEXCOORD1;
    float4 uv2 : TEXCOORD2;
    float2 uv8 : TEXCOORD8;
    float2 uv9 : TEXCOORD9;
};

float4 main(PSIn i) : SV_TARGET0 {
    uint w = 1u, h = 1u, n = 1u;
    DepthBuffer.GetDimensions(w, h, n);
    float2 duv = float2(i.uv8.x, 1.0f - i.uv8.y);
    int2 coord = clamp(int2(floor(duv * float2(w, h))), int2(0, 0), int2(int(w) - 1, int(h) - 1));

    // Take maximum hardware depth across all MSAA samples at the exact pixel center:
    // eliminates false (hwZ < mrtZ) blackout bands on grazing terrain slopes at 2x/4x/8x MSAA
    // while preserving genuine foreground non-MRT depth occlusion.
    float hwZ = 0.0f;
    [loop]
    for (uint s = 0u; s < n; ++s) {
        hwZ = max(hwZ, DepthBuffer.Load(coord, s));
    }

    float3 packed = FocusBuffer.SampleLevel(PointClamp, duv, 0.0f).xyz;
    float mrtZ = (packed.z * (1.0f / 256.0f) + packed.y) * (1.0f / 256.0f) + packed.x;

    float2 guv = float2(i.uv7.x, 1.0f - i.uv7.y);
    float g0 = GlareBuffer.SampleLevel(LinearClamp, guv, 0.0f).x;
    float g1 = FilterTexture.SampleLevel(LinearClamp, i.uv9, 0.0f).x;
    float3 godray = GodrayColor.xyz * (g0 * g1 * GodrayColor.w);

    float4 blur = ColorBuffer.SampleLevel(LinearClamp, i.uv1.xy, 0.0f) * 0.1f
                + ColorBuffer.SampleLevel(LinearClamp, i.uv0,    0.0f) * 0.4f
                + ColorBuffer.SampleLevel(LinearClamp, i.uv1.zw, 0.0f) * 0.2f
                + ColorBuffer.SampleLevel(LinearClamp, i.uv2.xy, 0.0f) * 0.2f
                + ColorBuffer.SampleLevel(LinearClamp, i.uv2.zw, 0.0f) * 0.1f;
    blur.xyz = godray * (1.0f - blur.xyz) + blur.xyz;

    return (hwZ < mrtZ) ? float4(0.0f, 0.0f, 0.0f, 0.0f) : blur;
}
)";

static INIT_ONCE            g_fixedGlareCompileOnce = INIT_ONCE_STATIC_INIT;
static std::vector<uint8_t> g_fixedGlareBytecode;

static BOOL CALLBACK CompileFixedGlareOnceCallback(PINIT_ONCE, PVOID, PVOID*) {
    HMODULE d3dcomp = LoadLibraryW(L"d3dcompiler_47.dll");
    if (!d3dcomp) {
        LogMsg("MsaaGroundFix: WARNING could not load d3dcompiler_47.dll (will use bytecode fallback)");
        return TRUE;
    }
    auto pD3DCompile = (PFN_D3DCompile)GetProcAddress(d3dcomp, "D3DCompile");
    if (!pD3DCompile) return TRUE;

    ID3DBlob* blob = nullptr;
    ID3DBlob* err  = nullptr;
    HRESULT hr = pD3DCompile(kFixedGlareDepthOcclusionPSCode, strlen(kFixedGlareDepthOcclusionPSCode),
                             "FixedGlareDepthOcclusionPS", nullptr, nullptr, "main", "ps_5_0",
                             (1 << 15), 0, &blob, &err);
    if (SUCCEEDED(hr) && blob && blob->GetBufferSize() > 0) {
        const uint8_t* ptr = (const uint8_t*)blob->GetBufferPointer();
        g_fixedGlareBytecode.assign(ptr, ptr + blob->GetBufferSize());
        LogMsg("MsaaGroundFix: Compiled ps_5_0 glare depth-occlusion fix shader (%zu bytes)", g_fixedGlareBytecode.size());
    } else {
        LogMsg("MsaaGroundFix: WARNING ps_5_0 compile failed (hr=0x%08X): %s",
               (unsigned)hr, err ? (const char*)err->GetBufferPointer() : "");
    }
    if (err)  err->Release();
    if (blob) blob->Release();
    return TRUE;
}

static bool EnsureFixedGlareBytecode() {
    InitOnceExecuteOnce(&g_fixedGlareCompileOnce, CompileFixedGlareOnceCallback, nullptr, nullptr);
    return !g_fixedGlareBytecode.empty();
}

// ----------------------------------------------------------------------------
// Runtime Shader Compilation & Face-Depth / Cleanse GPU Resources
// ----------------------------------------------------------------------------

static const char* kFullscreenVSCode = R"(
struct VSOut {
    float4 pos : SV_Position;
    float2 uv  : TEXCOORD0;
};
VSOut main(uint vid : SV_VertexID) {
    VSOut o;
    o.uv = float2((vid << 1) & 2, vid & 2);
    o.pos = float4(o.uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    return o;
}
)";

static const char* kCleansePSCode = R"(
cbuffer CleanseCB : register(b0) {
    float g_strength;
    float g_depthEps;
    uint  g_sampleCount;
    uint  g_reverseZ;
    int   g_depthW;
    int   g_depthH;
    int   g_aoW;
    int   g_aoH;
    int   g_dilatePx;
    float g_dilateDepthEps;
    uint  g_visualize;
    float g_pad;
};

#if MSAA_PASS
Texture2DMS<float> SceneDepthTex : register(t0);
Texture2DMS<float> FaceDepthTex  : register(t1);
#else
Texture2D<float>   SceneDepthTex : register(t0);
Texture2D<float>   FaceDepthTex  : register(t1);
#endif

bool IsWritten(float fz) {
    return (g_reverseZ != 0u) ? (fz > 0.000001f) : (fz < 0.999999f);
}

float EvalPixelCoverage(int2 p, out float avgSceneZ) {
#if MSAA_PASS
    uint hits = 0u;
    float sumZ = 0.0f;
    [loop]
    for (uint s = 0u; s < g_sampleCount; ++s) {
        float sz = SceneDepthTex.Load(p, s);
        float fz = FaceDepthTex.Load(p, s);
        sumZ += sz;
        if (IsWritten(fz) && abs(sz - fz) <= g_depthEps) {
            hits++;
        }
    }
    avgSceneZ = sumZ / float(max(g_sampleCount, 1u));
    return float(hits) / float(max(g_sampleCount, 1u));
#else
    float sz = SceneDepthTex.Load(int3(p, 0));
    float fz = FaceDepthTex.Load(int3(p, 0));
    avgSceneZ = sz;
    return (IsWritten(fz) && abs(sz - fz) <= g_depthEps) ? 1.0f : 0.0f;
#endif
}

float4 main(float4 svPos : SV_Position, float2 uv : TEXCOORD0) : SV_Target0 {
    int2 p = (g_aoW == g_depthW && g_aoH == g_depthH)
           ? int2(svPos.xy)
           : int2(uv * float2(g_depthW, g_depthH));
    p = clamp(p, int2(0, 0), int2(g_depthW - 1, g_depthH - 1));

    float centerSceneZ = 1.0f;
    float cov = EvalPixelCoverage(p, centerSceneZ);

    if (g_dilatePx > 0 && cov < 1.0f) {
        [loop]
        for (int dy = -g_dilatePx; dy <= g_dilatePx; ++dy) {
            [loop]
            for (int dx = -g_dilatePx; dx <= g_dilatePx; ++dx) {
                if (dx == 0 && dy == 0) continue;
                int2 q = clamp(p + int2(dx, dy), int2(0, 0), int2(g_depthW - 1, g_depthH - 1));
#if MSAA_PASS
                float nfz = FaceDepthTex.Load(q, 0);
#else
                float nfz = FaceDepthTex.Load(int3(q, 0));
#endif
                if (IsWritten(nfz) && abs(centerSceneZ - nfz) <= g_dilateDepthEps) {
                    cov = max(cov, 0.85f);
                }
            }
        }
    }

    float alpha = saturate(cov * g_strength);
    if (alpha <= 0.001f) discard;

    if (g_visualize != 0u) {
        return float4(0.0f, 0.0f, 0.0f, alpha);
    }
    return float4(1.0f, 1.0f, 1.0f, alpha);
}
)";

struct alignas(16) CleanseCBData {
    float    strength;
    float    depthEps;
    uint32_t sampleCount;
    uint32_t reverseZ;
    int32_t  depthW;
    int32_t  depthH;
    int32_t  aoW;
    int32_t  aoH;
    int32_t  dilatePx;
    float    dilateDepthEps;
    uint32_t visualize;
    float    pad;
};

struct GpuState {
    ID3D11Device*             device           = nullptr;
    ID3D11VertexShader*       fullscreenVS     = nullptr;
    ID3D11PixelShader*        cleansePS_Single = nullptr;
    ID3D11PixelShader*        cleansePS_MSAA   = nullptr;
    ID3D11Buffer*             cleanseCB        = nullptr;
    ID3D11BlendState*         cleanseBS        = nullptr;
    ID3D11RasterizerState*    cleanseRS        = nullptr;
    ID3D11DepthStencilState*  disabledDSS      = nullptr;
    ID3D11DepthStencilState*  writeLessEqDSS   = nullptr;
    ID3D11DepthStencilState*  writeGreaterEqDSS= nullptr;

    ID3D11Texture2D*          faceDepthTex     = nullptr;
    ID3D11DepthStencilView*   faceDepthDSV     = nullptr;
    ID3D11ShaderResourceView* faceDepthSRV     = nullptr;
    UINT                      faceW            = 0;
    UINT                      faceH            = 0;
    UINT                      faceSamples      = 0;
    UINT                      faceQuality      = 0;
    DXGI_FORMAT               faceTypelessFmt  = DXGI_FORMAT_UNKNOWN;
    bool                      shadersFailed    = false;

    void ReleaseDepthBuffers() {
        if (faceDepthSRV) { faceDepthSRV->Release(); faceDepthSRV = nullptr; }
        if (faceDepthDSV) { faceDepthDSV->Release(); faceDepthDSV = nullptr; }
        if (faceDepthTex) { faceDepthTex->Release(); faceDepthTex = nullptr; }
        faceW = faceH = faceSamples = faceQuality = 0;
        faceTypelessFmt = DXGI_FORMAT_UNKNOWN;
    }

    void ReleaseAll() {
        ReleaseDepthBuffers();
        if (fullscreenVS)      { fullscreenVS->Release();      fullscreenVS = nullptr; }
        if (cleansePS_Single)  { cleansePS_Single->Release();  cleansePS_Single = nullptr; }
        if (cleansePS_MSAA)    { cleansePS_MSAA->Release();    cleansePS_MSAA = nullptr; }
        if (cleanseCB)         { cleanseCB->Release();         cleanseCB = nullptr; }
        if (cleanseBS)         { cleanseBS->Release();         cleanseBS = nullptr; }
        if (cleanseRS)         { cleanseRS->Release();         cleanseRS = nullptr; }
        if (disabledDSS)       { disabledDSS->Release();       disabledDSS = nullptr; }
        if (writeLessEqDSS)    { writeLessEqDSS->Release();    writeLessEqDSS = nullptr; }
        if (writeGreaterEqDSS) { writeGreaterEqDSS->Release(); writeGreaterEqDSS = nullptr; }
        device = nullptr;
        shadersFailed = false;
    }
};

static GpuState g_gpu;

// Immediate-context render-thread tracking
static ID3D11DeviceContext*      g_trackedCtx          = nullptr;
static ID3D11ShaderResourceView* g_boundPsSRVs[16]     = {};
static ID3D11PixelShader*        g_boundPS             = nullptr;
static ID3D11PixelShader*        g_cachedPS            = nullptr;
static PsBindInfo                g_cachedPsInfo        = {};
static uint32_t                  g_cachedPsEpoch       = 0;
static ID3D11PixelShader*        g_swapCacheOrigPS     = nullptr;
static ID3D11PixelShader*        g_swapCachePatchedPS  = nullptr;
static uint32_t                  g_swapCacheEpoch      = 0;
static bool                      g_swapCacheFixAll     = false;

static ID3D11DepthStencilView*   g_lastSceneDSV        = nullptr;
static ID3D11Resource*           g_lastSceneDepthRes   = nullptr; // non-owning identity ptr
static UINT                      g_lastAoDepthW        = 0;
static UINT                      g_lastAoDepthH        = 0;
static UINT                      g_lastAoDepthSamples  = 0;
static bool                      g_faceDepthNeedsClear = true;
static bool                      g_isReverseZ          = false;
static uint32_t                  g_faceDrawsSinceClear = 0;
static uint64_t                  g_totalDrawCalls      = 0;
static bool                      g_inInternalDraw      = false;
static uint64_t                  g_renderAoCount       = 0;

// Function Pointer Types
using PFN_CreateTexture2D = HRESULT(STDMETHODCALLTYPE*)(
    ID3D11Device*, const D3D11_TEXTURE2D_DESC*, const D3D11_SUBRESOURCE_DATA*, ID3D11Texture2D**);
using PFN_CreateShaderResourceView = HRESULT(STDMETHODCALLTYPE*)(
    ID3D11Device*, ID3D11Resource*, const D3D11_SHADER_RESOURCE_VIEW_DESC*, ID3D11ShaderResourceView**);
using PFN_CreatePixelShader = HRESULT(STDMETHODCALLTYPE*)(
    ID3D11Device*, const void*, SIZE_T, ID3D11ClassLinkage*, ID3D11PixelShader**);

using PFN_PSSetShaderResources = void(STDMETHODCALLTYPE*)(
    ID3D11DeviceContext*, UINT, UINT, ID3D11ShaderResourceView* const*);
using PFN_PSSetShader = void(STDMETHODCALLTYPE*)(
    ID3D11DeviceContext*, ID3D11PixelShader*, ID3D11ClassInstance* const*, UINT);
using PFN_DrawIndexed = void(STDMETHODCALLTYPE*)(
    ID3D11DeviceContext*, UINT, UINT, INT);
using PFN_Draw = void(STDMETHODCALLTYPE*)(
    ID3D11DeviceContext*, UINT, UINT);
using PFN_DrawIndexedInstanced = void(STDMETHODCALLTYPE*)(
    ID3D11DeviceContext*, UINT, UINT, UINT, INT, UINT);
using PFN_DrawInstanced = void(STDMETHODCALLTYPE*)(
    ID3D11DeviceContext*, UINT, UINT, UINT, UINT);
using PFN_DrawIndexedInstancedIndirect = void(STDMETHODCALLTYPE*)(
    ID3D11DeviceContext*, ID3D11Buffer*, UINT);
using PFN_DrawInstancedIndirect = void(STDMETHODCALLTYPE*)(
    ID3D11DeviceContext*, ID3D11Buffer*, UINT);
using PFN_ClearDepthStencilView = void(STDMETHODCALLTYPE*)(
    ID3D11DeviceContext*, ID3D11DepthStencilView*, UINT, FLOAT, UINT8);
using PFN_ClearState = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*);

static PFN_CreateTexture2D          Orig_CreateTexture2D          = nullptr;
static PFN_CreateShaderResourceView Orig_CreateShaderResourceView = nullptr;
static PFN_CreatePixelShader        Orig_CreatePixelShader        = nullptr;

// Helpers to invoke the live underlying ID3D11DeviceContext dispatch table
static inline void CallOrig_PSSetShaderResources(
    ID3D11DeviceContext* pCtx, UINT s, UINT n, ID3D11ShaderResourceView* const* srvs) {
    ((PFN_PSSetShaderResources)g_origCtxVtbl[8])(pCtx, s, n, srvs);
}
static inline void CallOrig_PSSetShader(
    ID3D11DeviceContext* pCtx, ID3D11PixelShader* ps, ID3D11ClassInstance* const* ci, UINT n) {
    ((PFN_PSSetShader)g_origCtxVtbl[9])(pCtx, ps, ci, n);
}
static inline void CallOrig_Draw(ID3D11DeviceContext* pCtx, UINT v, UINT s) {
    ((PFN_Draw)g_origCtxVtbl[13])(pCtx, v, s);
}
static inline void CallOrig_ClearDepthStencilView(
    ID3D11DeviceContext* pCtx, ID3D11DepthStencilView* dsv, UINT flags, FLOAT d, UINT8 st) {
    ((PFN_ClearDepthStencilView)g_origCtxVtbl[53])(pCtx, dsv, flags, d, st);
}

static bool EnsureGpuPipelineResources(ID3D11Device* dev) {
    if (g_gpu.device != dev) {
        g_gpu.ReleaseAll();
        g_gpu.device = dev;
    }
    if (g_gpu.shadersFailed) return false;
    if (g_gpu.fullscreenVS && g_gpu.cleansePS_Single && g_gpu.cleansePS_MSAA) return true;

    HMODULE d3dcomp = LoadLibraryW(L"d3dcompiler_47.dll");
    if (!d3dcomp) {
        LogMsg("ERROR: Could not load d3dcompiler_47.dll");
        g_gpu.shadersFailed = true;
        return false;
    }
    auto pD3DCompile = (PFN_D3DCompile)GetProcAddress(d3dcomp, "D3DCompile");
    if (!pD3DCompile) {
        LogMsg("ERROR: Could not find D3DCompile in d3dcompiler_47.dll");
        g_gpu.shadersFailed = true;
        return false;
    }

    ID3DBlob* blob = nullptr;
    ID3DBlob* err  = nullptr;

    // 1. Fullscreen VS
    HRESULT hr = pD3DCompile(kFullscreenVSCode, strlen(kFullscreenVSCode), "CleanseVS",
                             nullptr, nullptr, "main", "vs_4_0", (1 << 15), 0, &blob, &err);
    if (FAILED(hr) || !blob) {
        LogMsg("ERROR: VS compile failed (hr=0x%08X): %s", (unsigned)hr, err ? (const char*)err->GetBufferPointer() : "");
        if (err) err->Release();
        g_gpu.shadersFailed = true;
        return false;
    }
    if (err) { err->Release(); err = nullptr; }
    hr = dev->CreateVertexShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &g_gpu.fullscreenVS);
    blob->Release(); blob = nullptr;
    if (FAILED(hr)) { g_gpu.shadersFailed = true; return false; }

    // 2. Single-sample Cleanse PS
    D3D_SHADER_MACRO singleMacros[] = { {"MSAA_PASS", "0"}, {nullptr, nullptr} };
    hr = pD3DCompile(kCleansePSCode, strlen(kCleansePSCode), "CleansePS_1x",
                     singleMacros, nullptr, "main", "ps_4_0", (1 << 15), 0, &blob, &err);
    if (FAILED(hr) || !blob) {
        LogMsg("ERROR: PS 1x compile failed (hr=0x%08X): %s", (unsigned)hr, err ? (const char*)err->GetBufferPointer() : "");
        if (err) err->Release();
        g_gpu.shadersFailed = true;
        return false;
    }
    if (err) { err->Release(); err = nullptr; }
    hr = Orig_CreatePixelShader
       ? Orig_CreatePixelShader(dev, blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &g_gpu.cleansePS_Single)
       : dev->CreatePixelShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &g_gpu.cleansePS_Single);
    blob->Release(); blob = nullptr;
    if (FAILED(hr)) { g_gpu.shadersFailed = true; return false; }

    // 3. MSAA Cleanse PS (ps_5_0 supports unsized Texture2DMS<float>; fallback to ps_4_1)
    D3D_SHADER_MACRO msaaMacros[] = { {"MSAA_PASS", "1"}, {nullptr, nullptr} };
    hr = pD3DCompile(kCleansePSCode, strlen(kCleansePSCode), "CleansePS_MSAA",
                     msaaMacros, nullptr, "main", "ps_5_0", (1 << 15), 0, &blob, &err);
    if (FAILED(hr) || !blob) {
        if (err) { err->Release(); err = nullptr; }
        hr = pD3DCompile(kCleansePSCode, strlen(kCleansePSCode), "CleansePS_MSAA",
                         msaaMacros, nullptr, "main", "ps_4_1", (1 << 15), 0, &blob, &err);
    }
    if (FAILED(hr) || !blob) {
        LogMsg("ERROR: PS MSAA compile failed (hr=0x%08X): %s", (unsigned)hr, err ? (const char*)err->GetBufferPointer() : "");
        if (err) err->Release();
        g_gpu.shadersFailed = true;
        return false;
    }
    if (err) { err->Release(); err = nullptr; }
    hr = Orig_CreatePixelShader
       ? Orig_CreatePixelShader(dev, blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &g_gpu.cleansePS_MSAA)
       : dev->CreatePixelShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &g_gpu.cleansePS_MSAA);
    blob->Release(); blob = nullptr;
    if (FAILED(hr)) { g_gpu.shadersFailed = true; return false; }

    // 4. Constant Buffer
    D3D11_BUFFER_DESC cbd = {};
    cbd.ByteWidth      = sizeof(CleanseCBData);
    cbd.Usage          = D3D11_USAGE_DYNAMIC;
    cbd.BindFlags      = D3D11_BIND_CONSTANT_BUFFER;
    cbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    dev->CreateBuffer(&cbd, nullptr, &g_gpu.cleanseCB);

    // 5. Alpha-Blend State (Out = 1.0 * alpha + OrigAO * (1 - alpha))
    D3D11_BLEND_DESC bd = {};
    bd.AlphaToCoverageEnable                 = FALSE;
    bd.IndependentBlendEnable                = FALSE;
    bd.RenderTarget[0].BlendEnable           = TRUE;
    bd.RenderTarget[0].SrcBlend              = D3D11_BLEND_SRC_ALPHA;
    bd.RenderTarget[0].DestBlend             = D3D11_BLEND_INV_SRC_ALPHA;
    bd.RenderTarget[0].BlendOp               = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].SrcBlendAlpha         = D3D11_BLEND_ONE;
    bd.RenderTarget[0].DestBlendAlpha        = D3D11_BLEND_INV_SRC_ALPHA;
    bd.RenderTarget[0].BlendOpAlpha          = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    dev->CreateBlendState(&bd, &g_gpu.cleanseBS);

    // 6. Rasterizer State
    D3D11_RASTERIZER_DESC rd = {};
    rd.FillMode        = D3D11_FILL_SOLID;
    rd.CullMode        = D3D11_CULL_NONE;
    rd.DepthClipEnable = TRUE;
    rd.ScissorEnable   = FALSE;
    dev->CreateRasterizerState(&rd, &g_gpu.cleanseRS);

    // 7. DepthStencil States
    D3D11_DEPTH_STENCIL_DESC dsd = {};
    dsd.DepthEnable    = FALSE;
    dsd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    dsd.DepthFunc      = D3D11_COMPARISON_ALWAYS;
    dsd.StencilEnable  = FALSE;
    dev->CreateDepthStencilState(&dsd, &g_gpu.disabledDSS);

    dsd.DepthEnable    = TRUE;
    dsd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    dsd.DepthFunc      = D3D11_COMPARISON_LESS_EQUAL;
    dev->CreateDepthStencilState(&dsd, &g_gpu.writeLessEqDSS);

    dsd.DepthFunc      = D3D11_COMPARISON_GREATER_EQUAL;
    dev->CreateDepthStencilState(&dsd, &g_gpu.writeGreaterEqDSS);

    LogMsg("Initialized Face HBAO Cleanse GPU pipeline resources on device %p", dev);
    return true;
}

static bool ResolveDepthFormats(DXGI_FORMAT inFmt, DXGI_FORMAT* outTypeless, DXGI_FORMAT* outDSV, DXGI_FORMAT* outSRV) {
    switch (inFmt) {
        case DXGI_FORMAT_R24G8_TYPELESS:
        case DXGI_FORMAT_D24_UNORM_S8_UINT:
        case DXGI_FORMAT_R24_UNORM_X8_TYPELESS:
            *outTypeless = DXGI_FORMAT_R24G8_TYPELESS;
            *outDSV      = DXGI_FORMAT_D24_UNORM_S8_UINT;
            *outSRV      = DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
            return true;
        case DXGI_FORMAT_R32_TYPELESS:
        case DXGI_FORMAT_D32_FLOAT:
        case DXGI_FORMAT_R32_FLOAT:
            *outTypeless = DXGI_FORMAT_R32_TYPELESS;
            *outDSV      = DXGI_FORMAT_D32_FLOAT;
            *outSRV      = DXGI_FORMAT_R32_FLOAT;
            return true;
        case DXGI_FORMAT_R32G8X24_TYPELESS:
        case DXGI_FORMAT_D32_FLOAT_S8X24_UINT:
        case DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS:
            *outTypeless = DXGI_FORMAT_R32G8X24_TYPELESS;
            *outDSV      = DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
            *outSRV      = DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
            return true;
        case DXGI_FORMAT_R16_TYPELESS:
        case DXGI_FORMAT_D16_UNORM:
        case DXGI_FORMAT_R16_UNORM:
            *outTypeless = DXGI_FORMAT_R16_TYPELESS;
            *outDSV      = DXGI_FORMAT_D16_UNORM;
            *outSRV      = DXGI_FORMAT_R16_UNORM;
            return true;
        default:
            return false;
    }
}

static bool EnsureFaceDepthBuffer(ID3D11Device* dev, const D3D11_TEXTURE2D_DESC& sceneDesc) {
    DXGI_FORMAT typelessFmt, dsvFmt, srvFmt;
    if (!ResolveDepthFormats(sceneDesc.Format, &typelessFmt, &dsvFmt, &srvFmt)) {
        return false;
    }
    if (g_gpu.device == dev && g_gpu.faceDepthTex &&
        g_gpu.faceW == sceneDesc.Width && g_gpu.faceH == sceneDesc.Height &&
        g_gpu.faceSamples == sceneDesc.SampleDesc.Count &&
        g_gpu.faceQuality == sceneDesc.SampleDesc.Quality &&
        g_gpu.faceTypelessFmt == typelessFmt) {
        return true;
    }

    if (!EnsureGpuPipelineResources(dev)) return false;
    g_gpu.ReleaseDepthBuffers();

    D3D11_TEXTURE2D_DESC td = {};
    td.Width              = sceneDesc.Width;
    td.Height             = sceneDesc.Height;
    td.MipLevels          = 1;
    td.ArraySize          = 1;
    td.Format             = typelessFmt;
    td.SampleDesc.Count   = sceneDesc.SampleDesc.Count;
    td.SampleDesc.Quality = sceneDesc.SampleDesc.Quality;
    td.Usage              = D3D11_USAGE_DEFAULT;
    td.BindFlags          = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;

    HRESULT hr = Orig_CreateTexture2D
               ? Orig_CreateTexture2D(dev, &td, nullptr, &g_gpu.faceDepthTex)
               : dev->CreateTexture2D(&td, nullptr, &g_gpu.faceDepthTex);
    if (FAILED(hr) || !g_gpu.faceDepthTex) {
        LogMsg("ERROR: Failed to create FaceDepthTex (%ux%u %uxMSAA fmt=%d hr=0x%08X)",
               td.Width, td.Height, td.SampleDesc.Count, (int)typelessFmt, (unsigned)hr);
        return false;
    }

    D3D11_DEPTH_STENCIL_VIEW_DESC dsvd = {};
    dsvd.Format = dsvFmt;
    dsvd.ViewDimension = (td.SampleDesc.Count > 1) ? D3D11_DSV_DIMENSION_TEXTURE2DMS : D3D11_DSV_DIMENSION_TEXTURE2D;
    hr = dev->CreateDepthStencilView(g_gpu.faceDepthTex, &dsvd, &g_gpu.faceDepthDSV);
    if (FAILED(hr) || !g_gpu.faceDepthDSV) {
        g_gpu.ReleaseDepthBuffers();
        return false;
    }

    D3D11_SHADER_RESOURCE_VIEW_DESC srvd = {};
    srvd.Format = srvFmt;
    if (td.SampleDesc.Count > 1) {
        srvd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMS;
    } else {
        srvd.ViewDimension       = D3D11_SRV_DIMENSION_TEXTURE2D;
        srvd.Texture2D.MipLevels = 1;
    }
    hr = Orig_CreateShaderResourceView
       ? Orig_CreateShaderResourceView(dev, g_gpu.faceDepthTex, &srvd, &g_gpu.faceDepthSRV)
       : dev->CreateShaderResourceView(g_gpu.faceDepthTex, &srvd, &g_gpu.faceDepthSRV);
    if (FAILED(hr) || !g_gpu.faceDepthSRV) {
        g_gpu.ReleaseDepthBuffers();
        return false;
    }

    g_gpu.faceW           = td.Width;
    g_gpu.faceH           = td.Height;
    g_gpu.faceSamples     = td.SampleDesc.Count;
    g_gpu.faceQuality     = td.SampleDesc.Quality;
    g_gpu.faceTypelessFmt = typelessFmt;
    g_faceDepthNeedsClear = true;
    g_faceDrawsSinceClear = 0;

    LogMsg("Created FaceDepthBuffer: %ux%u, %ux MSAA (q=%u), fmt=%d",
           td.Width, td.Height, td.SampleDesc.Count, td.SampleDesc.Quality, (int)typelessFmt);
    return true;
}

// ----------------------------------------------------------------------------
// Character Face Draw Detection & Hardware Depth Capture
// ----------------------------------------------------------------------------
static bool g_loggedFirstCartoonPS   = false;
static bool g_loggedFirstActiveClean = false;
static bool g_loggedFirstMsaaShiftPS = false;

static ID3D11ShaderResourceView* GetBoundOrQueryPsSRV(ID3D11DeviceContext* pCtx, int8_t slot) {
    if (slot < 0 || slot >= 16) return nullptr;
    ID3D11ShaderResourceView* srv = g_boundPsSRVs[slot];
    if (!srv && pCtx) {
        pCtx->PSGetShaderResources((UINT)slot, 1, &srv);
        if (srv) {
            g_boundPsSRVs[slot] = srv;
            srv->Release();
        }
    }
    return srv;
}

static bool IsCurrentDrawCharacterFace(ID3D11DeviceContext* pCtx) {
    ID3D11PixelShader* curPS = g_boundPS;
    if (!curPS && pCtx) {
        pCtx->PSGetShader(&curPS, nullptr, nullptr);
        if (curPS) {
            g_boundPS = curPS;
            curPS->Release();
        }
    }
    if (!curPS) return false;

    uint32_t curEpoch = g_psEpoch.load(std::memory_order_acquire);
    if (curPS != g_cachedPS || curEpoch != g_cachedPsEpoch) {
        AcquireSRWLockShared(&g_psLock);
        auto it = g_psMap.find(curPS);
        g_cachedPsInfo = (it != g_psMap.end()) ? it->second : PsBindInfo{};
        ReleaseSRWLockShared(&g_psLock);
        g_cachedPS      = curPS;
        g_cachedPsEpoch = curEpoch;
    }

    const PsBindInfo& ps = g_cachedPsInfo;
    if (!ps.relevant) return false;

    // Across all 678 character/NPC models in CS3:
    //   - 0 / 1,556 face materials, 0 / 312 faceparts, and 0 eyeballs use NormalMapSampler!
    //   - NormalMapSampler >= 0 exclusively appears on clothing, hair, ribbons, armor, and metal
    //     (including the 83 clothing/ribbon materials where artists left dlight_skin bound and
    //      the 2 metal/jewel materials that reuse eyes_sphere).
    if (ps.normalSlot >= 0 || ps.cubeSlot >= 0) return false;

    // 1. Check Eyeball shader FIRST (eyeballs bind SphereMapSampler = eyes_sphere* with normalSlot == -1)
    if (ps.sphereSlot >= 0) {
        if (!g_cfg.maskEyes) return false;
        ID3D11ShaderResourceView* sSrv = GetBoundOrQueryPsSRV(pCtx, ps.sphereSlot);
        if (!sSrv) return false;
        AcquireSRWLockShared(&g_assetLock);
        bool isEye = (g_eyeSphereSRVs.find(sSrv) != g_eyeSphereSRVs.end());
        ReleaseSRWLockShared(&g_assetLock);
        return isEye; // Never fall through on sphere-mapped materials (hair/glossy clothes)
    }

    // 2. Main CartoonMapSampler pass (OpaqueChr DefaultFPShader):
    //    Faces, mouth/teeth (faceparts), and clean non-normal-mapped skin bind dlight_skin*
    //    with normalSlot == -1 && sphereSlot == -1.
    //    NOTE: Do NOT match cartoonSlot == -1 passes! In CS3, cartoonSlot == -1 on character
    //    atlases is OutlineDefaultFPShader (back-face toon outline) & ForceTransparentDepthFPShader,
    //    which previously leaked onto clothes whenever body skin shared a diffuse atlas with clothes!
    if (ps.cartoonSlot >= 0) {
        ID3D11ShaderResourceView* cSrv = GetBoundOrQueryPsSRV(pCtx, ps.cartoonSlot);
        if (!cSrv) return false;

        AcquireSRWLockShared(&g_assetLock);
        bool isSkin       = (g_skinRampSRVs.find(cSrv) != g_skinRampSRVs.end());
        bool isDlightConv = (!isSkin && ps.diffuseSlot >= 0 &&
                             g_dlightConvSRVs.find(cSrv) != g_dlightConvSRVs.end());
        ReleaseSRWLockShared(&g_assetLock);

        if (isSkin) return true;
        if (isDlightConv) {
            ID3D11ShaderResourceView* dSrv = GetBoundOrQueryPsSRV(pCtx, ps.diffuseSlot);
            if (!dSrv) return false;
            AcquireSRWLockShared(&g_assetLock);
            bool isEnneaFace = (g_enneaFaceDiffSRVs.find(dSrv) != g_enneaFaceDiffSRVs.end());
            ReleaseSRWLockShared(&g_assetLock);
            return isEnneaFace;
        }
        return false;
    }

    return false;
}

static bool GetResource2DDesc(ID3D11View* view, D3D11_TEXTURE2D_DESC* outDesc, ID3D11Resource** outRawRes = nullptr);

template <typename DrawCallable>
static void ExecuteDrawWithFaceCapture(ID3D11DeviceContext* pCtx, DrawCallable&& doOrigDraw) {
    g_totalDrawCalls++;
    doOrigDraw();
    if (g_inInternalDraw || !g_cfg.enabled || pCtx != g_trackedCtx) return;
    if (!IsCurrentDrawCharacterFace(pCtx)) return;

    ID3D11RenderTargetView* rtvs[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
    ID3D11DepthStencilView* origDSV = nullptr;
    pCtx->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, rtvs, &origDSV);

    auto releaseTargets = [&]() {
        for (UINT i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i) {
            if (rtvs[i]) rtvs[i]->Release();
        }
        if (origDSV) origDSV->Release();
    };

    if (!origDSV) {
        releaseTargets();
        return;
    }

    ID3D11Resource* dsvRes = nullptr;
    origDSV->GetResource(&dsvRes);
    if (!dsvRes) {
        releaseTargets();
        return;
    }
    ID3D11Texture2D* dsvTex = nullptr;
    D3D11_TEXTURE2D_DESC dsvDesc = {};
    if (FAILED(dsvRes->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&dsvTex)) || !dsvTex) {
        dsvRes->Release();
        releaseTargets();
        return;
    }
    dsvTex->GetDesc(&dsvDesc);
    dsvTex->Release();
    bool exactSceneResMatch = (g_lastSceneDepthRes != nullptr && dsvRes == g_lastSceneDepthRes);
    dsvRes->Release();

    // Reject depth-only passes (shadow maps, ForceTransparentDepth camera-fade prepasses) where rtvs[0] == nullptr
    // and offscreen reflections/thumbnails whose dimensions/MSAA differ from SceneDepth!
    if (!rtvs[0]) {
        releaseTargets();
        return;
    }

    bool sizeMatchesScene = false;
    if (exactSceneResMatch) {
        sizeMatchesScene = true;
    } else if (g_lastAoDepthW > 0 && g_lastAoDepthH > 0) {
        sizeMatchesScene = (dsvDesc.ArraySize == 1 &&
                            dsvDesc.Width == g_lastAoDepthW &&
                            dsvDesc.Height == g_lastAoDepthH &&
                            dsvDesc.SampleDesc.Count == g_lastAoDepthSamples);
    } else {
        sizeMatchesScene = (dsvDesc.ArraySize == 1 &&
                            dsvDesc.Width >= 640 && dsvDesc.Height >= 360 &&
                            dsvDesc.Width != dsvDesc.Height);
    }
    if (!sizeMatchesScene) {
        releaseTargets();
        return;
    }

    // Capture opaque / alpha-tested draws that participate in SceneDepth (rejects alpha-blended decals)
    ID3D11DepthStencilState* origDSS = nullptr;
    UINT origStencilRef = 0;
    pCtx->OMGetDepthStencilState(&origDSS, &origStencilRef);

    ID3D11BlendState* origBS = nullptr;
    FLOAT origBF[4] = {};
    UINT origSM = 0xFFFFFFFF;
    pCtx->OMGetBlendState(&origBS, origBF, &origSM);
    bool blendEnabled = false;
    if (origBS) {
        D3D11_BLEND_DESC bdesc = {};
        origBS->GetDesc(&bdesc);
        blendEnabled = (bdesc.RenderTarget[0].BlendEnable != FALSE);
        origBS->Release();
    }

    bool writesDepth = !blendEnabled;
    bool revZ = false;
    if (origDSS) {
        D3D11_DEPTH_STENCIL_DESC dsd = {};
        origDSS->GetDesc(&dsd);
        if (!dsd.DepthEnable || dsd.DepthWriteMask != D3D11_DEPTH_WRITE_MASK_ALL) {
            writesDepth = false;
        }
        if (dsd.DepthFunc == D3D11_COMPARISON_GREATER || dsd.DepthFunc == D3D11_COMPARISON_GREATER_EQUAL) {
            revZ = true;
        }
    }
    if (!writesDepth) {
        if (origDSS) origDSS->Release();
        releaseTargets();
        return;
    }

    ID3D11Device* dev = nullptr;
    pCtx->GetDevice(&dev);
    if (!dev || !EnsureFaceDepthBuffer(dev, dsvDesc)) {
        if (dev) dev->Release();
        if (origDSS) origDSS->Release();
        releaseTargets();
        return;
    }
    dev->Release();

    g_lastSceneDSV = origDSV;
    g_isReverseZ   = revZ;

    if (g_faceDepthNeedsClear) {
        CallOrig_ClearDepthStencilView(pCtx, g_gpu.faceDepthDSV, D3D11_CLEAR_DEPTH, revZ ? 0.0f : 1.0f, 0);
        g_faceDepthNeedsClear = false;
        g_faceDrawsSinceClear = 0;
    }

    // Replay the exact draw into g_gpu.faceDepthDSV (null color RTVs, stencil disabled)
    pCtx->OMSetRenderTargets(0, nullptr, g_gpu.faceDepthDSV);
    pCtx->OMSetDepthStencilState(revZ ? g_gpu.writeGreaterEqDSS : g_gpu.writeLessEqDSS, 0);

    g_inInternalDraw = true;
    doOrigDraw();
    g_inInternalDraw = false;
    g_faceDrawsSinceClear++;

    // Restore exact render targets and depth-stencil state
    pCtx->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, rtvs, origDSV);
    pCtx->OMSetDepthStencilState(origDSS, origStencilRef);

    if (origDSS) origDSS->Release();
    releaseTargets();
}

// ----------------------------------------------------------------------------
// D3D11 Device & Shadow ImmediateContext Hooks
// ----------------------------------------------------------------------------
static HRESULT STDMETHODCALLTYPE Hook_CreateTexture2D(
    ID3D11Device* pDev,
    const D3D11_TEXTURE2D_DESC* pDesc,
    const D3D11_SUBRESOURCE_DATA* pInitialData,
    ID3D11Texture2D** ppTexture2D)
{
    HRESULT hr = Orig_CreateTexture2D(pDev, pDesc, pInitialData, ppTexture2D);
    if (SUCCEEDED(hr) && ppTexture2D && *ppTexture2D && pDesc) {
        ID3D11Resource* resPtr = static_cast<ID3D11Resource*>(*ppTexture2D);
        int matchKind = 0; // 1 = skin ramp, 2 = eye sphere, 3 = dlight_conv, 4 = Ennea face diffuse

        if (pInitialData && pInitialData[0].pSysMem && pDesc->ArraySize == 1 && pDesc->MipLevels >= 1) {
            if (pDesc->Width == 512 && pDesc->Height == 16) {
                uint64_t h = Fnv1a64(pInitialData[0].pSysMem, 1024);
                if (h == HASH_DLIGHT_SKIN_CONV || h == HASH_DLIGHT_SKIN_BC1) {
                    matchKind = 1;
                }
            } else if (pDesc->Width == 128 && pDesc->Height == 128) {
                uint64_t h = Fnv1a64(pInitialData[0].pSysMem, 1024);
                if (h == HASH_EYES_SPHERE_CONV || h == HASH_EYES_SPHERE_BC1 || h == HASH_EYES_SPHERE_ALT128) {
                    matchKind = 2;
                }
            } else if (pDesc->Width == 64 && pDesc->Height == 64) {
                uint64_t h = Fnv1a64(pInitialData[0].pSysMem, 1024);
                if (h == HASH_EYES_SPHERE_MCBURN) {
                    matchKind = 2;
                }
            } else if (pDesc->Width == 256 && pDesc->Height == 8) {
                uint64_t h = Fnv1a64(pInitialData[0].pSysMem, 1024);
                if (h == HASH_DLIGHT_CONV) {
                    matchKind = 3;
                }
            } else if (pDesc->Width == 512 && pDesc->Height == 512) {
                uint64_t h = Fnv1a64(pInitialData[0].pSysMem, 1024);
                if (h == HASH_ENNEA_FACE_DIFF || h == HASH_THERESIA_FACE_DIFF) {
                    matchKind = 4;
                }
            }
        }

        AcquireSRWLockExclusive(&g_assetLock);
        g_skinRampTex.erase(resPtr);
        g_eyeSphereTex.erase(resPtr);
        g_dlightConvTex.erase(resPtr);
        g_enneaFaceDiffTex.erase(resPtr);
        if (matchKind == 1) {
            g_skinRampTex.insert(resPtr);
        } else if (matchKind == 2) {
            g_eyeSphereTex.insert(resPtr);
        } else if (matchKind == 3) {
            g_dlightConvTex.insert(resPtr);
        } else if (matchKind == 4) {
            g_enneaFaceDiffTex.insert(resPtr);
        }
        ReleaseSRWLockExclusive(&g_assetLock);

        if (matchKind == 1) {
            LogMsg("Detected character skin toon ramp texture: %p (%ux%u mips=%u fmt=%d)",
                   resPtr, pDesc->Width, pDesc->Height, pDesc->MipLevels, (int)pDesc->Format);
        } else if (matchKind == 2) {
            LogMsg("Detected character eye sphere texture: %p (%ux%u mips=%u fmt=%d)",
                   resPtr, pDesc->Width, pDesc->Height, pDesc->MipLevels, (int)pDesc->Format);
        } else if (matchKind == 4) {
            LogMsg("Detected CS4 dlight_conv face diffuse texture (Ennea/Theresia): %p (%ux%u mips=%u fmt=%d)",
                   resPtr, pDesc->Width, pDesc->Height, pDesc->MipLevels, (int)pDesc->Format);
        }
    }
    return hr;
}

static HRESULT STDMETHODCALLTYPE Hook_CreateShaderResourceView(
    ID3D11Device* pDev,
    ID3D11Resource* pResource,
    const D3D11_SHADER_RESOURCE_VIEW_DESC* pDesc,
    ID3D11ShaderResourceView** ppSRV)
{
    HRESULT hr = Orig_CreateShaderResourceView(pDev, pResource, pDesc, ppSRV);
    if (SUCCEEDED(hr) && ppSRV && *ppSRV) {
        ID3D11ShaderResourceView* srv = *ppSRV;
        ID3D11Resource* checkRes = nullptr;
        srv->GetResource(&checkRes);

        int taggedKind = 0;
        AcquireSRWLockExclusive(&g_assetLock);
        g_skinRampSRVs.erase(srv);
        g_eyeSphereSRVs.erase(srv);
        g_dlightConvSRVs.erase(srv);
        g_enneaFaceDiffSRVs.erase(srv);

        if ((pResource && g_skinRampTex.find(pResource) != g_skinRampTex.end()) ||
            (checkRes  && g_skinRampTex.find(checkRes)  != g_skinRampTex.end())) {
            g_skinRampSRVs.insert(srv);
            taggedKind = 1;
        } else if ((pResource && g_eyeSphereTex.find(pResource) != g_eyeSphereTex.end()) ||
                   (checkRes  && g_eyeSphereTex.find(checkRes)  != g_eyeSphereTex.end())) {
            g_eyeSphereSRVs.insert(srv);
            taggedKind = 2;
        } else if ((pResource && g_dlightConvTex.find(pResource) != g_dlightConvTex.end()) ||
                   (checkRes  && g_dlightConvTex.find(checkRes)  != g_dlightConvTex.end())) {
            g_dlightConvSRVs.insert(srv);
            taggedKind = 3;
        } else if ((pResource && g_enneaFaceDiffTex.find(pResource) != g_enneaFaceDiffTex.end()) ||
                   (checkRes  && g_enneaFaceDiffTex.find(checkRes)  != g_enneaFaceDiffTex.end())) {
            g_enneaFaceDiffSRVs.insert(srv);
            taggedKind = 4;
        }
        ReleaseSRWLockExclusive(&g_assetLock);

        if (checkRes) checkRes->Release();
        if (taggedKind == 1) {
            g_statSkinSrvCount.fetch_add(1, std::memory_order_relaxed);
            LogMsg("Tagged skin ramp SRV: %p (for tex %p)", srv, pResource);
        } else if (taggedKind == 2) {
            LogMsg("Tagged eye sphere SRV: %p (for tex %p)", srv, pResource);
        } else if (taggedKind == 4) {
            LogMsg("Tagged Ennea face diffuse SRV: %p (for tex %p)", srv, pResource);
        }
    }
    return hr;
}

static HRESULT STDMETHODCALLTYPE Hook_CreatePixelShader(
    ID3D11Device* pDev,
    const void* pShaderBytecode,
    SIZE_T BytecodeLength,
    ID3D11ClassLinkage* pClassLinkage,
    ID3D11PixelShader** ppPixelShader)
{
    HRESULT hr = Orig_CreatePixelShader(pDev, pShaderBytecode, BytecodeLength, pClassLinkage, ppPixelShader);
    if (SUCCEEDED(hr) && ppPixelShader && *ppPixelShader) {
        ID3D11PixelShader* origPS = *ppPixelShader;
        PsBindInfo info = ParsePixelShaderRdef(pShaderBytecode, BytecodeLength);
        if (info.cartoonSlot >= 0) {
            g_statCartoonPsCount.fetch_add(1, std::memory_order_relaxed);
            if (!g_loggedFirstCartoonPS) {
                g_loggedFirstCartoonPS = true;
                LogMsg("Parsed first character toon PS (%p): diffuse=t%d, cartoon=t%d, normal=t%d, sphere=t%d",
                       origPS, (int)info.diffuseSlot, (int)info.cartoonSlot, (int)info.normalSlot, (int)info.sphereSlot);
            }
        }

        // Build optional MSAA PostFX depth-fix replacement shaders upfront so F9 toggles instantaneously
        ID3D11PixelShader* glareFixPS   = nullptr;
        ID3D11PixelShader* depthShiftPS = nullptr;
        if (info.hasDepthTexMS) {
            if (info.isFinalPostFx && info.hasFocusBuf && HasLdMsAndMrt2Unpack(pShaderBytecode, BytecodeLength)) {
                if (EnsureFixedGlareBytecode()) {
                    HRESULT hrF = Orig_CreatePixelShader(
                        pDev, g_fixedGlareBytecode.data(), g_fixedGlareBytecode.size(), pClassLinkage, &glareFixPS);
                    if (FAILED(hrF)) glareFixPS = nullptr;
                }
                if (!glareFixPS) {
                    // Fallback: patch +0.5 shift directly in original DXBC #110 bytecode
                    std::vector<uint8_t> patched;
                    uint32_t hits = 0;
                    if (PatchMsaaDepthHalfPixelShift(pShaderBytecode, BytecodeLength, patched, &hits) && hits > 0) {
                        HRESULT hrF = Orig_CreatePixelShader(
                            pDev, patched.data(), patched.size(), pClassLinkage, &glareFixPS);
                        if (FAILED(hrF)) glareFixPS = nullptr;
                    }
                }
                if (glareFixPS) {
                    g_statMsaaGlarePsCount.fetch_add(1, std::memory_order_relaxed);
                    LogMsg("MsaaGroundFix: Patched MSAA glare/godray depth-occlusion PS (%p -> %p, sz=%zu)",
                           origPS, glareFixPS, BytecodeLength);
                }
            } else {
                std::vector<uint8_t> patched;
                uint32_t hits = 0;
                if (PatchMsaaDepthHalfPixelShift(pShaderBytecode, BytecodeLength, patched, &hits) && hits > 0) {
                    HRESULT hrP = Orig_CreatePixelShader(
                        pDev, patched.data(), patched.size(), pClassLinkage, &depthShiftPS);
                    if (SUCCEEDED(hrP) && depthShiftPS) {
                        g_statMsaaDepthShiftPsCount.fetch_add(1, std::memory_order_relaxed);
                        if (!g_loggedFirstMsaaShiftPS) {
                            g_loggedFirstMsaaShiftPS = true;
                            LogMsg("MsaaGroundFix: Patched first PostFX MSAA_DEPTH +0.5 shift PS (%p -> %p, hits=%u, [%s])",
                                   origPS, depthShiftPS, hits, info.texSummary);
                        }
                    } else {
                        depthShiftPS = nullptr;
                    }
                }
            }
        }

        ID3D11PixelShader* staleToRelease1 = nullptr;
        ID3D11PixelShader* staleToRelease2 = nullptr;
        AcquireSRWLockExclusive(&g_psLock);
        g_psMap[origPS] = info;
        auto it1 = g_msaaGlareFixPs.find(origPS);
        if (it1 != g_msaaGlareFixPs.end()) {
            staleToRelease1 = it1->second;
            g_msaaGlareFixPs.erase(it1);
        }
        auto it2 = g_msaaDepthShiftPs.find(origPS);
        if (it2 != g_msaaDepthShiftPs.end()) {
            staleToRelease2 = it2->second;
            g_msaaDepthShiftPs.erase(it2);
        }
        if (glareFixPS)   g_msaaGlareFixPs[origPS]   = glareFixPS;
        if (depthShiftPS) g_msaaDepthShiftPs[origPS] = depthShiftPS;
        g_psEpoch.fetch_add(1, std::memory_order_release);
        ReleaseSRWLockExclusive(&g_psLock);

        if (staleToRelease1) staleToRelease1->Release();
        if (staleToRelease2) staleToRelease2->Release();
    }
    return hr;
}

static void STDMETHODCALLTYPE Hook_PSSetShaderResources(
    ID3D11DeviceContext* pCtx,
    UINT StartSlot,
    UINT NumViews,
    ID3D11ShaderResourceView* const* ppSRVs)
{
    if (!g_inInternalDraw) {
        if (pCtx != g_trackedCtx) {
            memset(g_boundPsSRVs, 0, sizeof(g_boundPsSRVs));
            g_boundPS = nullptr;
            g_trackedCtx = pCtx;
        }
        if (StartSlot < 16 && NumViews > 0) {
            UINT endSlot = StartSlot + NumViews;
            if (endSlot > 16) endSlot = 16;
            for (UINT s = StartSlot; s < endSlot; ++s) {
                g_boundPsSRVs[s] = ppSRVs ? ppSRVs[s - StartSlot] : nullptr;
            }
        }
    }
    CallOrig_PSSetShaderResources(pCtx, StartSlot, NumViews, ppSRVs);
}

static void STDMETHODCALLTYPE Hook_PSSetShader(
    ID3D11DeviceContext* pCtx,
    ID3D11PixelShader* pPixelShader,
    ID3D11ClassInstance* const* ppClassInstances,
    UINT NumClassInstances)
{
    ID3D11PixelShader* shaderToBind = pPixelShader;
    if (!g_inInternalDraw) {
        if (pCtx != g_trackedCtx) {
            memset(g_boundPsSRVs, 0, sizeof(g_boundPsSRVs));
            g_swapCacheOrigPS    = nullptr;
            g_swapCachePatchedPS = nullptr;
            g_trackedCtx = pCtx;
        }
        g_boundPS = pPixelShader;

        if (g_cfg.msaaGroundFix && pPixelShader && pCtx == g_trackedCtx) {
            uint32_t curEpoch = g_psEpoch.load(std::memory_order_acquire);
            bool fixAll = g_cfg.msaaFixAllPostFxDepth;
            if (pPixelShader != g_swapCacheOrigPS || curEpoch != g_swapCacheEpoch || fixAll != g_swapCacheFixAll) {
                ID3D11PixelShader* repl = nullptr;
                AcquireSRWLockShared(&g_psLock);
                auto it = g_msaaGlareFixPs.find(pPixelShader);
                if (it != g_msaaGlareFixPs.end()) {
                    repl = it->second;
                } else if (fixAll) {
                    auto it2 = g_msaaDepthShiftPs.find(pPixelShader);
                    if (it2 != g_msaaDepthShiftPs.end()) {
                        repl = it2->second;
                    }
                }
                ReleaseSRWLockShared(&g_psLock);
                g_swapCacheOrigPS    = pPixelShader;
                g_swapCachePatchedPS = repl;
                g_swapCacheEpoch     = curEpoch;
                g_swapCacheFixAll    = fixAll;
            }
            if (g_swapCachePatchedPS) {
                shaderToBind = g_swapCachePatchedPS;
            }
        }
    }
    CallOrig_PSSetShader(pCtx, shaderToBind, ppClassInstances, NumClassInstances);
}

static void STDMETHODCALLTYPE Hook_DrawIndexed(
    ID3D11DeviceContext* pCtx,
    UINT IndexCount,
    UINT StartIndexLocation,
    INT BaseVertexLocation)
{
    ExecuteDrawWithFaceCapture(pCtx, [&]() {
        ((PFN_DrawIndexed)g_origCtxVtbl[12])(pCtx, IndexCount, StartIndexLocation, BaseVertexLocation);
    });
}

static void STDMETHODCALLTYPE Hook_Draw(
    ID3D11DeviceContext* pCtx,
    UINT VertexCount,
    UINT StartVertexLocation)
{
    ExecuteDrawWithFaceCapture(pCtx, [&]() {
        ((PFN_Draw)g_origCtxVtbl[13])(pCtx, VertexCount, StartVertexLocation);
    });
}

static void STDMETHODCALLTYPE Hook_DrawIndexedInstanced(
    ID3D11DeviceContext* pCtx,
    UINT IndexCountPerInstance,
    UINT InstanceCount,
    UINT StartIndexLocation,
    INT BaseVertexLocation,
    UINT StartInstanceLocation)
{
    ExecuteDrawWithFaceCapture(pCtx, [&]() {
        ((PFN_DrawIndexedInstanced)g_origCtxVtbl[20])(
            pCtx, IndexCountPerInstance, InstanceCount, StartIndexLocation, BaseVertexLocation, StartInstanceLocation);
    });
}

static void STDMETHODCALLTYPE Hook_DrawInstanced(
    ID3D11DeviceContext* pCtx,
    UINT VertexCountPerInstance,
    UINT InstanceCount,
    UINT StartVertexLocation,
    UINT StartInstanceLocation)
{
    ExecuteDrawWithFaceCapture(pCtx, [&]() {
        ((PFN_DrawInstanced)g_origCtxVtbl[21])(
            pCtx, VertexCountPerInstance, InstanceCount, StartVertexLocation, StartInstanceLocation);
    });
}

static void STDMETHODCALLTYPE Hook_DrawIndexedInstancedIndirect(
    ID3D11DeviceContext* pCtx,
    ID3D11Buffer* pBufferForArgs,
    UINT AlignedByteOffsetForArgs)
{
    ExecuteDrawWithFaceCapture(pCtx, [&]() {
        ((PFN_DrawIndexedInstancedIndirect)g_origCtxVtbl[39])(pCtx, pBufferForArgs, AlignedByteOffsetForArgs);
    });
}

static void STDMETHODCALLTYPE Hook_DrawInstancedIndirect(
    ID3D11DeviceContext* pCtx,
    ID3D11Buffer* pBufferForArgs,
    UINT AlignedByteOffsetForArgs)
{
    ExecuteDrawWithFaceCapture(pCtx, [&]() {
        ((PFN_DrawInstancedIndirect)g_origCtxVtbl[40])(pCtx, pBufferForArgs, AlignedByteOffsetForArgs);
    });
}

static void PollHotkeys();

static void STDMETHODCALLTYPE Hook_ClearDepthStencilView(
    ID3D11DeviceContext* pCtx,
    ID3D11DepthStencilView* pDepthStencilView,
    UINT ClearFlags,
    FLOAT Depth,
    UINT8 Stencil)
{
    CallOrig_ClearDepthStencilView(pCtx, pDepthStencilView, ClearFlags, Depth, Stencil);
    if (!g_inInternalDraw) {
        PollHotkeys();
    }
    if (!g_inInternalDraw && (ClearFlags & D3D11_CLEAR_DEPTH) && pDepthStencilView) {
        bool isSceneClear = (pDepthStencilView == g_lastSceneDSV);
        if (!isSceneClear && g_lastSceneDepthRes) {
            ID3D11Resource* rawRes = nullptr;
            D3D11_TEXTURE2D_DESC dd = {};
            if (GetResource2DDesc(pDepthStencilView, &dd, &rawRes) && rawRes == g_lastSceneDepthRes) {
                isSceneClear = true;
            }
        }
        if (isSceneClear) {
            g_faceDepthNeedsClear = true;
            g_faceDrawsSinceClear = 0;
        }
    }
}

static void STDMETHODCALLTYPE Hook_ClearState(ID3D11DeviceContext* pCtx) {
    if (pCtx == g_trackedCtx) {
        memset(g_boundPsSRVs, 0, sizeof(g_boundPsSRVs));
        g_boundPS            = nullptr;
        g_swapCacheOrigPS    = nullptr;
        g_swapCachePatchedPS = nullptr;
    }
    ((PFN_ClearState)g_origCtxVtbl[110])(pCtx);
}

static INIT_ONCE g_shadowVtblInitOnce = INIT_ONCE_STATIC_INIT;
static BOOL CALLBACK InitShadowVtblCallback(PINIT_ONCE, PVOID, PVOID*) {
    g_shadowCtxVtbl[8]   = (void*)&Hook_PSSetShaderResources;
    g_shadowCtxVtbl[9]   = (void*)&Hook_PSSetShader;
    g_shadowCtxVtbl[12]  = (void*)&Hook_DrawIndexed;
    g_shadowCtxVtbl[13]  = (void*)&Hook_Draw;
    g_shadowCtxVtbl[20]  = (void*)&Hook_DrawIndexedInstanced;
    g_shadowCtxVtbl[21]  = (void*)&Hook_DrawInstanced;
    g_shadowCtxVtbl[39]  = (void*)&Hook_DrawIndexedInstancedIndirect;
    g_shadowCtxVtbl[40]  = (void*)&Hook_DrawInstancedIndirect;
    g_shadowCtxVtbl[53]  = (void*)&Hook_ClearDepthStencilView;
    g_shadowCtxVtbl[110] = (void*)&Hook_ClearState;
    return TRUE;
}

static void EnsureContextShadowHooked(ID3D11DeviceContext* pCtx) {
    if (!pCtx) return;
    InitOnceExecuteOnce(&g_shadowVtblInitOnce, InitShadowVtblCallback, nullptr, nullptr);
    void** curVtbl = *(void***)pCtx;
    if (curVtbl == g_shadowCtxVtbl) return;

    g_origCtxVtbl = curVtbl;
    DWORD oldProt = 0;
    if (VirtualProtect(pCtx, sizeof(void*), PAGE_READWRITE, &oldProt)) {
        *(void***)pCtx = g_shadowCtxVtbl;
        VirtualProtect(pCtx, sizeof(void*), oldProt, &oldProt);
    }
    g_trackedCtx = pCtx;
    LogMsg("Installed persistent shadow vtable on ImmediateContext %p (origVtbl=%p -> shadow=%p)",
           pCtx, curVtbl, g_shadowCtxVtbl);
}

template <typename FnType>
static void PatchVtableSlot(void** vtbl, size_t idx, FnType hookFn, FnType* outOrigFn) {
    if (!vtbl || vtbl[idx] == (void*)hookFn) return;
    DWORD oldProt = 0;
    if (VirtualProtect(&vtbl[idx], sizeof(void*), PAGE_EXECUTE_READWRITE, &oldProt)) {
        if (!*outOrigFn) {
            *outOrigFn = (FnType)vtbl[idx];
        }
        vtbl[idx] = (void*)hookFn;
        VirtualProtect(&vtbl[idx], sizeof(void*), oldProt, &oldProt);
    }
}

static void InstallMouseCameraHooks();

static void HookD3D11DeviceAndContext(ID3D11Device* pDevice) {
    if (!pDevice) return;
    void** devVtbl = *(void***)pDevice;
    bool alreadyHooked = (devVtbl[5] == (void*)&Hook_CreateTexture2D);
    PatchVtableSlot(devVtbl, 5,  &Hook_CreateTexture2D,          &Orig_CreateTexture2D);
    PatchVtableSlot(devVtbl, 7,  &Hook_CreateShaderResourceView, &Orig_CreateShaderResourceView);
    PatchVtableSlot(devVtbl, 15, &Hook_CreatePixelShader,        &Orig_CreatePixelShader);

    ID3D11DeviceContext* immCtx = nullptr;
    pDevice->GetImmediateContext(&immCtx);
    if (immCtx) {
        EnsureContextShadowHooked(immCtx);
        immCtx->Release();
    }
    if (!alreadyHooked) {
        LogMsg("Hooked ID3D11Device (%p) vtable", pDevice);
    }
    InstallMouseCameraHooks();
}

// ----------------------------------------------------------------------------
// Optional Mouse Camera Fix (ed8_4_PC.exe Field & Battle Camera Call Hooks)
// ----------------------------------------------------------------------------
// Fixes three vanilla CS4 PC mouse-camera bugs without affecting gamepads:
//   1. Deadzone drop: Field camera (0x1E452F) applies the 0.1f gamepad stick
//      deadzone to mouse delta / 12.0f, discarding every frame <= 1.2 counts
//      so slow mouse movement produces zero camera rotation.
//   2. Molasses yaw inertia: 0x1E46BE decays mouse yawVel ([cam+0x244]) by
//      2.5/3.5 per frame after stopping, causing ~12 frames of FPS-dependent
//      horizontal coasting while pitch ([cam+0x248]) stops dead immediately.
//   3. Low & asymmetric sensitivity: Scales yawVel/pitchVel cleanly in float
//      before camera rotation so both axes feel 1:1, snappy, and FPS-independent.
using PFN_FieldCam_Update = uint8_t(*)(void* cam, float dt);
using PFN_Input_GetStick  = float*(*)(void* inputMgr, float* outStick, int stickId, uint8_t a4, int a5, uint8_t* outIsMouse);
using PFN_Cam_LerpSpeed   = float(*)(float t, float a, float b);
using PFN_Cam_SmoothFollow = void(*)(void* cam, float dt);

static PFN_FieldCam_Update  Orig_FieldCam_Update  = nullptr;
static PFN_Input_GetStick   Orig_Input_GetStick   = nullptr;
static PFN_Cam_LerpSpeed    Orig_Cam_LerpSpeed    = nullptr;
static PFN_Cam_SmoothFollow Orig_Cam_SmoothFollow = nullptr;

static std::atomic<bool> g_mouseHooksAttempted{false};
static bool              g_mouseHooksInstalled           = false;
static void*             g_activeFieldCam                = nullptr;
static void**            g_frameTimerGlobalPtr           = nullptr;
static float             g_fieldCamCurrentDt             = 0.0f;
static bool              g_fieldCamThisFrameIsMouse      = false;
static bool              g_fieldCamMovedByMouseThisFrame = false;
static bool              g_mouseOrbitActive              = false;
static float             g_mouseOrbitIdleSec             = 0.0f;
static bool              g_hasPrevOrbitYaw               = false;
static float             g_prevOrbitYaw                  = 0.0f;

static float WrapPi(float a) {
    static constexpr float kPi  = 3.14159265358979323846f;
    static constexpr float k2Pi = 6.28318530717958647692f;
    while (a >  kPi) a -= k2Pi;
    while (a < -kPi) a += k2Pi;
    return a;
}

static float* Hook_FieldCam_GetStick(
    void* inputMgr, float* outStick, int stickId, uint8_t a4, int a5, uint8_t* outIsMouse)
{
    float* ret = Orig_Input_GetStick(inputMgr, outStick, stickId, a4, a5, outIsMouse);
    if (g_cfg.mouseCamFix && outIsMouse && *outIsMouse != 0 && outStick) {
        g_fieldCamThisFrameIsMouse = true;
        // Bypass 0.1f analog-stick deadzone for mouse (exact raw delta is read at 0x1E47F0)
        float sx = outStick[0], sy = outStick[1];
        float len2 = sx * sx + sy * sy;
        if (len2 > 0.0f && len2 < 0.0625f) { // len < 0.25f
            float scale = 0.25f / sqrtf(len2);
            outStick[0] = sx * scale;
            outStick[1] = sy * scale;
        }
    } else {
        g_fieldCamThisFrameIsMouse = false;
        // Yield immediately to smooth vanilla follow if gamepad right-stick is moved
        if (outStick && (outStick[0] * outStick[0] + outStick[1] * outStick[1]) > 0.01f) {
            g_mouseOrbitActive = false;
            g_hasPrevOrbitYaw  = false;
        }
    }
    return ret;
}

static float* Hook_BattleCam_GetStick(
    void* inputMgr, float* outStick, int stickId, uint8_t a4, int a5, uint8_t* outIsMouse)
{
    float* ret = Orig_Input_GetStick(inputMgr, outStick, stickId, a4, a5, outIsMouse);
    if (g_cfg.mouseCamFix && outIsMouse && *outIsMouse != 0 && outStick) {
        // Nudge slow 1-count mouse deltas just above battle camera's 0.1f*(60/FPS) deadzone
        float sx = outStick[0], sy = outStick[1];
        float len2 = sx * sx + sy * sy;
        if (len2 > 0.0f && len2 < 0.0144f) { // len < 0.12f
            float scale = 0.12f / sqrtf(len2);
            outStick[0] = sx * scale;
            outStick[1] = sy * scale;
        }
    }
    return ret;
}

static float Hook_FieldCam_LerpSpeed(float t, float a, float b) {
    float speed = Orig_Cam_LerpSpeed(t, a, b);
    if (g_cfg.mouseCamFix && g_fieldCamThisFrameIsMouse && g_activeFieldCam) {
        auto* camBytes = (uint8_t*)g_activeFieldCam;
        if ((*(const uint16_t*)(camBytes + 0x8CA) & 0x40u) == 0) {
            // Cancel CS4's 0x1E48DD dt / smoothedFrameTime mismatch so 1 mouse count always
            // produces the exact same angle regardless of frame-time variance (240Hz smooth).
            float dtFix = 1.0f;
            if (g_frameTimerGlobalPtr && g_fieldCamCurrentDt > 0.0005f && g_fieldCamCurrentDt < 0.25f) {
                void* ft = *g_frameTimerGlobalPtr;
                if (ft) {
                    double smoothedDt = *(const double*)((const uint8_t*)ft + 0x20);
                    if (smoothedDt > 0.0005 && smoothedDt < 0.25) {
                        float ratio = (float)(smoothedDt / (double)g_fieldCamCurrentDt);
                        if (ratio >= 0.25f && ratio <= 4.0f) {
                            dtFix = ratio;
                        }
                    }
                }
            }
            *(float*)(camBytes + 0x244) *= g_cfg.mouseYawScale * dtFix;
            *(float*)(camBytes + 0x248) *= g_cfg.mousePitchScale * dtFix;
        }
    }
    return speed;
}

static uint8_t Hook_FieldCam_Update(void* cam, float dt) {
    g_activeFieldCam = cam;
    g_fieldCamCurrentDt = dt;
    g_fieldCamThisFrameIsMouse = false;
    g_fieldCamMovedByMouseThisFrame = false;

    uint8_t ret = Orig_FieldCam_Update(cam, dt);

    if (g_cfg.mouseCamFix && cam) {
        auto* camBytes = (uint8_t*)cam;
        bool isReset = ((*(const uint16_t*)(camBytes + 0x8CA) & 0x40u) != 0);
        if (isReset) {
            g_mouseOrbitActive = false;
            g_hasPrevOrbitYaw  = false;
        } else if (g_fieldCamThisFrameIsMouse) {
            if (g_cfg.mouseNoInertia) {
                *(float*)(camBytes + 0x244) = 0.0f;
                *(float*)(camBytes + 0x248) = 0.0f;
            }
            g_fieldCamMovedByMouseThisFrame = true;
            g_mouseOrbitActive  = true;
            g_mouseOrbitIdleSec = 0.0f;
        }
    } else {
        g_mouseOrbitActive = false;
        g_hasPrevOrbitYaw  = false;
    }

    g_activeFieldCam = nullptr;
    g_fieldCamThisFrameIsMouse = false;
    return ret;
}

static void Hook_FieldCam_SmoothFollow(void* cam, float dt) {
    if (g_cfg.mouseCamFix && g_cfg.mouseNoSmoothing && g_mouseOrbitActive && cam) {
        auto* camBytes = (uint8_t*)cam;
        uint16_t camFlags  = *(const uint16_t*)(camBytes + 0x130);
        uint16_t ctrlFlags = *(const uint16_t*)(camBytes + 0x8CA);
        if ((camFlags & 0x0030u) != 0 || (ctrlFlags & 0x0040u) != 0) {
            // Engine snap/lock or camera reset active: yield cleanly to vanilla
            g_mouseOrbitActive = false;
            g_hasPrevOrbitYaw  = false;
        } else {
            // Orbit-only spherical interpolation around prevLookAt:
            //   - NEVER snaps prevLookAt (walking/running follow stays 100% silky-smooth!)
            //   - Only SLERPs camera arm (prevEye - prevLookAt) -> (targetEye - targetLookAt)
            //     at RotationSmoothMs (default 10ms: smooths 240Hz discrete mouse counts with
            //     zero perceptible drift; set RotationSmoothMs=0 for raw 0ms instant lock).
            auto* prevEye  = (float*)(camBytes + 0x154);
            auto* prevLook = (float*)(camBytes + 0x164);
            const auto* targLook = (const float*)(camBytes + 0x86C);
            const auto* targEye  = (const float*)(camBytes + 0x87C);

            float curArmX  = prevEye[0] - prevLook[0];
            float curArmY  = prevEye[1] - prevLook[1];
            float curArmZ  = prevEye[2] - prevLook[2];
            float targArmX = targEye[0] - targLook[0];
            float targArmY = targEye[1] - targLook[1];
            float targArmZ = targEye[2] - targLook[2];

            float curLen  = sqrtf(curArmX * curArmX + curArmY * curArmY + curArmZ * curArmZ);
            float targLen = sqrtf(targArmX * targArmX + targArmY * targArmY + targArmZ * targArmZ);
            if (curLen > 0.05f && targLen > 0.05f) {
                float cx = curArmX / curLen,  cy = curArmY / curLen,  cz = curArmZ / curLen;
                float tx = targArmX / targLen, ty = targArmY / targLen, tz = targArmZ / targLen;

                float dot = cx * tx + cy * ty + cz * tz;
                if (dot >  1.0f) dot =  1.0f;
                if (dot < -1.0f) dot = -1.0f;
                float angle = acosf(dot);

                if (angle > 1.5f) {
                    // Sudden teleport / cutscene camera cut: yield safely to vanilla
                    g_mouseOrbitActive = false;
                    g_hasPrevOrbitYaw  = false;
                } else {
                    float smoothSec = g_cfg.mouseRotationSmoothMs * 0.001f;
                    float alpha = 1.0f;
                    if (smoothSec > 0.0001f && angle > 0.0004f && dt > 0.0f && dt < 0.25f) {
                        alpha = 1.0f - expf(-dt / smoothSec);
                        if (alpha < 0.0f) alpha = 0.0f;
                        if (alpha > 1.0f) alpha = 1.0f;
                    }

                    float nx = tx, ny = ty, nz = tz;
                    if (alpha < 0.9999f) {
                        if (angle > 0.001f) {
                            float invSin = 1.0f / sinf(angle);
                            float w0 = sinf((1.0f - alpha) * angle) * invSin;
                            float w1 = sinf(alpha * angle) * invSin;
                            nx = w0 * cx + w1 * tx;
                            ny = w0 * cy + w1 * ty;
                            nz = w0 * cz + w1 * tz;
                        } else {
                            nx = cx + (tx - cx) * alpha;
                            ny = cy + (ty - cy) * alpha;
                            nz = cz + (tz - cz) * alpha;
                        }
                        float nlen = sqrtf(nx * nx + ny * ny + nz * nz);
                        if (nlen > 1e-6f) { nx /= nlen; ny /= nlen; nz /= nlen; }
                    }
                    float newLen = curLen + (targLen - curLen) * alpha;

                    // Advance prevLook ONLY by the engine's 0.1m yaw-circle offset (0x1E35C8)
                    // without disturbing smooth character walking follow!
                    float curYaw = *(const float*)(camBytes + 0x890);
                    if (g_hasPrevOrbitYaw) {
                        float dYaw = WrapPi(curYaw - g_prevOrbitYaw);
                        float nextYaw = g_prevOrbitYaw + dYaw * alpha;
                        prevLook[0] += -0.1f * (sinf(nextYaw) - sinf(g_prevOrbitYaw));
                        prevLook[2] += -0.1f * (cosf(nextYaw) - cosf(g_prevOrbitYaw));
                        g_prevOrbitYaw = nextYaw;
                    } else {
                        g_prevOrbitYaw    = curYaw;
                        g_hasPrevOrbitYaw = true;
                    }

                    prevEye[0] = prevLook[0] + nx * newLen;
                    prevEye[1] = prevLook[1] + ny * newLen;
                    prevEye[2] = prevLook[2] + nz * newLen;

                    if (!g_fieldCamMovedByMouseThisFrame) {
                        g_mouseOrbitIdleSec += (dt > 0.0f && dt < 0.25f) ? dt : 0.016f;
                        if (g_mouseOrbitIdleSec > 0.25f && angle <= 0.0004f) {
                            g_mouseOrbitActive = false;
                            g_hasPrevOrbitYaw  = false;
                        }
                    }
                }
            } else {
                g_mouseOrbitActive = false;
                g_hasPrevOrbitYaw  = false;
            }
        }
    }
    g_fieldCamMovedByMouseThisFrame = false;
    Orig_Cam_SmoothFollow(cam, dt);
}

static uint8_t* AllocNearExecutableMemory(uintptr_t targetAddr, size_t size) {
    SYSTEM_INFO si = {};
    GetSystemInfo(&si);
    uintptr_t gran = si.dwAllocationGranularity ? (uintptr_t)si.dwAllocationGranularity : 0x10000ull;
    uintptr_t minAddr = (targetAddr > 0x70000000ull) ? (targetAddr - 0x70000000ull) : gran;
    if (minAddr < (uintptr_t)si.lpMinimumApplicationAddress) {
        minAddr = (uintptr_t)si.lpMinimumApplicationAddress;
    }
    uintptr_t maxAddr = targetAddr + 0x70000000ull;
    if (maxAddr < targetAddr || maxAddr > (uintptr_t)si.lpMaximumApplicationAddress) {
        maxAddr = (uintptr_t)si.lpMaximumApplicationAddress;
    }

    for (int dir = 0; dir < 2; ++dir) {
        uintptr_t cur = (dir == 0)
            ? ((targetAddr + 0x04000000ull + gran - 1) & ~(gran - 1))
            : ((targetAddr > gran) ? ((targetAddr - gran) & ~(gran - 1)) : 0);
        while (cur >= minAddr && cur < maxAddr) {
            MEMORY_BASIC_INFORMATION mbi = {};
            if (!VirtualQuery((LPCVOID)cur, &mbi, sizeof(mbi))) break;
            if (mbi.State == MEM_FREE) {
                uintptr_t regBase = (uintptr_t)mbi.BaseAddress;
                uintptr_t regEnd  = regBase + mbi.RegionSize;
                uintptr_t cand = (dir == 0)
                    ? ((regBase + gran - 1) & ~(gran - 1))
                    : ((regEnd > size) ? ((regEnd - size) & ~(gran - 1)) : 0);
                if (cand >= regBase && cand + size <= regEnd && cand >= minAddr && cand + size <= maxAddr) {
                    void* p = VirtualAlloc((LPVOID)cand, size, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
                    if (p) return (uint8_t*)p;
                }
            }
            if (dir == 0) {
                uintptr_t next = (uintptr_t)mbi.BaseAddress + mbi.RegionSize;
                if (next <= cur) break;
                cur = (next + gran - 1) & ~(gran - 1);
            } else {
                uintptr_t base = (uintptr_t)mbi.BaseAddress;
                if (base <= minAddr || base <= gran) break;
                cur = (base - gran) & ~(gran - 1);
            }
        }
    }
    return nullptr;
}

static bool PatchCallSiteRel32(
    uint8_t* exeBase,
    uint32_t callRva,
    const uint8_t expected5[5],
    uint8_t* relaySlot,
    void* hookFn,
    void** outOrigTarget)
{
    uint8_t* site = exeBase + callRva;
    if (memcmp(site, expected5, 5) != 0) return false;

    int32_t origRel = 0;
    memcpy(&origRel, site + 1, 4);
    uintptr_t origTarget = (uintptr_t)(site + 5) + (intptr_t)origRel;

    intptr_t newRel = (intptr_t)relaySlot - (intptr_t)(site + 5);
    if (newRel < INT32_MIN || newRel > INT32_MAX) return false;

    // 14-byte absolute jump relay: jmp qword ptr [rip + 0]; dq hookFn
    relaySlot[0] = 0xFF;
    relaySlot[1] = 0x25;
    relaySlot[2] = 0x00;
    relaySlot[3] = 0x00;
    relaySlot[4] = 0x00;
    relaySlot[5] = 0x00;
    uint64_t dst = (uint64_t)(uintptr_t)hookFn;
    memcpy(relaySlot + 6, &dst, 8);
    relaySlot[14] = 0x90;
    relaySlot[15] = 0x90;

    if (outOrigTarget && !*outOrigTarget) {
        *outOrigTarget = (void*)origTarget;
    }

    DWORD oldProt = 0;
    if (!VirtualProtect(site, 5, PAGE_EXECUTE_READWRITE, &oldProt)) return false;
    int32_t rel32 = (int32_t)newRel;
    memcpy(site + 1, &rel32, 4);
    FlushInstructionCache(GetCurrentProcess(), site, 5);
    VirtualProtect(site, 5, oldProt, &oldProt);
    return true;
}

static void InstallMouseCameraHooks() {
    if (g_mouseHooksAttempted.exchange(true, std::memory_order_acq_rel)) return;

    HMODULE exeMod = GetModuleHandleW(nullptr);
    if (!exeMod) return;
    auto* base = (uint8_t*)exeMod;
    auto* dos  = (IMAGE_DOS_HEADER*)base;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return;
    auto* nt   = (IMAGE_NT_HEADERS*)(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return;
    if (nt->OptionalHeader.SizeOfImage < 0x3500000u) {
        LogMsg("MouseCameraFix: EXE image too small (0x%X), skipping camera hooks", nt->OptionalHeader.SizeOfImage);
        return;
    }

    // Verify 0x621374 (mov rax, [rip + 0x2ea9f4d] -> FrameTimer* global at RVA 0x34CB2C8)
    static constexpr uint32_t kRvaFrameTimerLoad = 0x621374u;
    static constexpr uint8_t  kExpFrameTimerLoad[7] = { 0x48, 0x8B, 0x05, 0x4D, 0x9F, 0xEA, 0x02 };
    if (memcmp(base + kRvaFrameTimerLoad, kExpFrameTimerLoad, 7) == 0) {
        g_frameTimerGlobalPtr = (void**)(base + 0x34CB2C8u);
    }

    static constexpr uint32_t kRvaFieldUpdate  = 0x1E2C5Du; // call 0x1E43F0
    static constexpr uint32_t kRvaFieldStick   = 0x1E44E6u; // call 0xB1E20
    static constexpr uint32_t kRvaFieldLerp    = 0x1E48CEu; // call 0x1E1460
    static constexpr uint32_t kRvaBattleStick  = 0x1DBACCu; // call 0xB1E20
    static constexpr uint32_t kRvaSmoothFollow = 0x2ADDACu; // call 0x1E9350

    static constexpr uint8_t kExpFieldUpdate[5]  = { 0xE8, 0x8E, 0x17, 0x00, 0x00 };
    static constexpr uint8_t kExpFieldStick[5]   = { 0xE8, 0x35, 0xD9, 0xEC, 0xFF };
    static constexpr uint8_t kExpFieldLerp[5]    = { 0xE8, 0x8D, 0xCB, 0xFF, 0xFF };
    static constexpr uint8_t kExpBattleStick[5]  = { 0xE8, 0x4F, 0x63, 0xED, 0xFF };
    static constexpr uint8_t kExpSmoothFollow[5] = { 0xE8, 0x9F, 0xB5, 0xF3, 0xFF };

    bool fieldSigOk =
        memcmp(base + kRvaFieldUpdate, kExpFieldUpdate, 5) == 0 &&
        memcmp(base + kRvaFieldStick,  kExpFieldStick,  5) == 0 &&
        memcmp(base + kRvaFieldLerp,   kExpFieldLerp,   5) == 0;
    bool battleSigOk =
        memcmp(base + kRvaBattleStick, kExpBattleStick, 5) == 0;
    bool smoothSigOk =
        memcmp(base + kRvaSmoothFollow, kExpSmoothFollow, 5) == 0;

    if (!fieldSigOk) {
        LogMsg("MouseCameraFix: ed8_4_PC.exe signature mismatch (not patched; skipping safely)");
        return;
    }

    uint8_t* relayPage = AllocNearExecutableMemory((uintptr_t)base + kRvaFieldUpdate, 4096);
    if (!relayPage) {
        LogMsg("MouseCameraFix: ERROR failed to allocate ±2GB relay page near %p", base);
        return;
    }

    bool ok1 = PatchCallSiteRel32(base, kRvaFieldUpdate, kExpFieldUpdate, relayPage + 0x00,
                                  (void*)&Hook_FieldCam_Update, (void**)&Orig_FieldCam_Update);
    bool ok2 = PatchCallSiteRel32(base, kRvaFieldStick,  kExpFieldStick,  relayPage + 0x10,
                                  (void*)&Hook_FieldCam_GetStick, (void**)&Orig_Input_GetStick);
    bool ok3 = PatchCallSiteRel32(base, kRvaFieldLerp,   kExpFieldLerp,   relayPage + 0x20,
                                  (void*)&Hook_FieldCam_LerpSpeed, (void**)&Orig_Cam_LerpSpeed);
    bool ok4 = battleSigOk && PatchCallSiteRel32(base, kRvaBattleStick, kExpBattleStick, relayPage + 0x30,
                                                 (void*)&Hook_BattleCam_GetStick, (void**)&Orig_Input_GetStick);
    bool ok5 = smoothSigOk && PatchCallSiteRel32(base, kRvaSmoothFollow, kExpSmoothFollow, relayPage + 0x40,
                                                 (void*)&Hook_FieldCam_SmoothFollow, (void**)&Orig_Cam_SmoothFollow);

    FlushInstructionCache(GetCurrentProcess(), relayPage, 80);
    DWORD oldProt = 0;
    VirtualProtect(relayPage, 4096, PAGE_EXECUTE_READ, &oldProt);

    g_mouseHooksInstalled = (ok1 && ok2 && ok3);
    LogMsg("MouseCameraFix: Installed camera hooks (field=%d,%d,%d smooth=%d battle=%d ft=%d, relay=%p, Enabled=%d, NoInertia=%d, NoSmooth=%d, SmoothMs=%.1f, Yaw=%.2f, Pitch=%.2f)",
           (int)ok1, (int)ok2, (int)ok3, (int)ok5, (int)ok4, (int)(g_frameTimerGlobalPtr != nullptr), relayPage,
           (int)g_cfg.mouseCamFix, (int)g_cfg.mouseNoInertia, (int)g_cfg.mouseNoSmoothing,
           g_cfg.mouseRotationSmoothMs, g_cfg.mouseYawScale, g_cfg.mousePitchScale);
}

// ----------------------------------------------------------------------------
// NVIDIA HBAO+ (GFSDK_SSAO_D3D11.win64.dll v3.1) RenderAO Hook
// ----------------------------------------------------------------------------
using PFN_GFSDK_RenderAO = int(STDMETHODCALLTYPE*)(
    void* pAOContext,
    ID3D11DeviceContext* pDeviceContext,
    const void* pInput,
    const void* pParams,
    const void* pOutput,
    uint32_t renderMask);

static PFN_GFSDK_RenderAO Orig_RenderAO = nullptr;

static uint64_t g_lastHotkeyPollMs    = 0;
static bool     g_prevToggleDown      = false;
static bool     g_prevMsaaToggleDown  = false;
static bool     g_prevMouseToggleDown = false;
static bool     g_prevReloadDown      = false;

static void PollHotkeys() {
    uint64_t now = GetTickCount64();
    if (now - g_lastHotkeyPollMs < 33ull) return;
    g_lastHotkeyPollMs = now;

    if (g_cfg.toggleKey != 0) {
        bool down = (GetAsyncKeyState(g_cfg.toggleKey) & 0x8000) != 0;
        if (down && !g_prevToggleDown) {
            g_cfg.enabled = !g_cfg.enabled;
            LogMsg("Hotkey toggled Face HBAO Fix -> %s", g_cfg.enabled ? "ON" : "OFF");
            PlayAsyncBeep(g_cfg.enabled ? 880 : 440);
        }
        g_prevToggleDown = down;
    }
    if (g_cfg.msaaGroundToggleKey != 0) {
        bool down = (GetAsyncKeyState(g_cfg.msaaGroundToggleKey) & 0x8000) != 0;
        if (down && !g_prevMsaaToggleDown) {
            g_cfg.msaaGroundFix = !g_cfg.msaaGroundFix;
            LogMsg("Hotkey toggled MSAA Ground Fix -> %s (FixAllPostFxMsaaDepth=%d, glarePS=%u, depthShiftPS=%u)",
                   g_cfg.msaaGroundFix ? "ON" : "OFF",
                   (int)g_cfg.msaaFixAllPostFxDepth,
                   g_statMsaaGlarePsCount.load(std::memory_order_relaxed),
                   g_statMsaaDepthShiftPsCount.load(std::memory_order_relaxed));
            PlayAsyncBeep(g_cfg.msaaGroundFix ? 988 : 330);
        }
        g_prevMsaaToggleDown = down;
    }
    if (g_cfg.mouseCamToggleKey != 0) {
        bool down = (GetAsyncKeyState(g_cfg.mouseCamToggleKey) & 0x8000) != 0;
        if (down && !g_prevMouseToggleDown) {
            g_cfg.mouseCamFix = !g_cfg.mouseCamFix;
            LogMsg("Hotkey toggled Mouse Camera Fix -> %s (hooks=%d, NoInertia=%d, NoSmooth=%d, SmoothMs=%.1f, Yaw=%.2f, Pitch=%.2f)",
                   g_cfg.mouseCamFix ? "ON" : "OFF", (int)g_mouseHooksInstalled,
                   (int)g_cfg.mouseNoInertia, (int)g_cfg.mouseNoSmoothing,
                   g_cfg.mouseRotationSmoothMs, g_cfg.mouseYawScale, g_cfg.mousePitchScale);
            PlayAsyncBeep(g_cfg.mouseCamFix ? 1175 : 294);
        }
        g_prevMouseToggleDown = down;
    }
    if (g_cfg.reloadIniKey != 0) {
        bool down = (GetAsyncKeyState(g_cfg.reloadIniKey) & 0x8000) != 0;
        if (down && !g_prevReloadDown) {
            LoadConfig();
            LogMsg("Reloaded hbao_face_fix.ini (HbaoFaceFix=%d [MaskStrength=%.2f, Dilate=%d], MsaaGroundFix=%d [FixAllPostFx=%d], MouseCamFix=%d [Yaw=%.2f, Pitch=%.2f, NoInertia=%d, NoSmooth=%d, SmoothMs=%.1f])",
                   (int)g_cfg.enabled, g_cfg.maskStrength, g_cfg.edgeDilatePixels,
                   (int)g_cfg.msaaGroundFix, (int)g_cfg.msaaFixAllPostFxDepth,
                   (int)g_cfg.mouseCamFix, g_cfg.mouseYawScale, g_cfg.mousePitchScale,
                   (int)g_cfg.mouseNoInertia, (int)g_cfg.mouseNoSmoothing, g_cfg.mouseRotationSmoothMs);
            PlayAsyncBeep(660);
        }
        g_prevReloadDown = down;
    }
}

static bool GetResource2DDesc(ID3D11View* view, D3D11_TEXTURE2D_DESC* outDesc, ID3D11Resource** outRawRes) {
    if (!view || !outDesc) return false;
    ID3D11Resource* res = nullptr;
    view->GetResource(&res);
    if (!res) return false;
    if (outRawRes) *outRawRes = res; // non-owning identity snapshot
    ID3D11Texture2D* tex = nullptr;
    bool ok = false;
    if (SUCCEEDED(res->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&tex)) && tex) {
        tex->GetDesc(outDesc);
        tex->Release();
        ok = true;
    }
    res->Release();
    return ok;
}

static int STDMETHODCALLTYPE Hook_RenderAO(
    void* pAOContext,
    ID3D11DeviceContext* pCtx,
    const void* pInput,
    const void* pParams,
    const void* pOutput,
    uint32_t renderMask)
{
    PollHotkeys();
    EnsureContextShadowHooked(pCtx);

    int status = Orig_RenderAO(pAOContext, pCtx, pInput, pParams, pOutput, renderMask);
    if (status != 0 || !pCtx || !pInput || !pOutput) {
        g_faceDepthNeedsClear = true;
        g_faceDrawsSinceClear = 0;
        return status;
    }

    auto sceneDepthSRV = *(ID3D11ShaderResourceView* const*)((const uint8_t*)pInput + 0x68);
    auto aoRTV         = *(ID3D11RenderTargetView* const*)((const uint8_t*)pOutput + 0x00);

    D3D11_TEXTURE2D_DESC depthDesc = {};
    D3D11_TEXTURE2D_DESC aoDesc    = {};
    ID3D11Resource* rawDepthRes    = nullptr;
    if (GetResource2DDesc(sceneDepthSRV, &depthDesc, &rawDepthRes) && GetResource2DDesc(aoRTV, &aoDesc)) {
        g_lastSceneDepthRes  = rawDepthRes;
        g_lastAoDepthW       = depthDesc.Width;
        g_lastAoDepthH       = depthDesc.Height;
        g_lastAoDepthSamples = depthDesc.SampleDesc.Count;

        if (g_renderAoCount < 2) {
            LogMsg("RenderAO #%llu: SceneDepth=%ux%u (%ux MSAA fmt=%d), SSAOBuffer=%ux%u (fmt=%d), totalDraws=%llu, cartoonPS=%u, skinSRVs=%u, faceDraws=%u, msaaGlarePS=%u, msaaDepthShiftPS=%u",
                   (unsigned long long)g_renderAoCount,
                   depthDesc.Width, depthDesc.Height, depthDesc.SampleDesc.Count, (int)depthDesc.Format,
                   aoDesc.Width, aoDesc.Height, (int)aoDesc.Format,
                   (unsigned long long)g_totalDrawCalls,
                   g_statCartoonPsCount.load(std::memory_order_relaxed),
                   g_statSkinSrvCount.load(std::memory_order_relaxed),
                   g_faceDrawsSinceClear,
                   g_statMsaaGlarePsCount.load(std::memory_order_relaxed),
                   g_statMsaaDepthShiftPsCount.load(std::memory_order_relaxed));
        }
        g_renderAoCount++;

        if (g_cfg.enabled && g_cfg.maskStrength > 0.001f &&
            g_faceDrawsSinceClear > 0 && g_gpu.faceDepthSRV &&
            g_gpu.faceW == depthDesc.Width && g_gpu.faceH == depthDesc.Height &&
            g_gpu.faceSamples == depthDesc.SampleDesc.Count &&
            g_gpu.fullscreenVS && g_gpu.cleanseCB && g_gpu.cleanseBS && g_gpu.cleanseRS && g_gpu.disabledDSS)
        {
            if (!g_loggedFirstActiveClean) {
                g_loggedFirstActiveClean = true;
                LogMsg("Active Face-Cleanse pass executing! faceDraws=%u (%ux%u %uxMSAA)",
                       g_faceDrawsSinceClear, depthDesc.Width, depthDesc.Height, depthDesc.SampleDesc.Count);
            }
            // Save all D3D11 state modified by our cleanse pass
            ID3D11RenderTargetView* savedRTVs[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
            ID3D11DepthStencilView* savedDSV = nullptr;
            pCtx->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, savedRTVs, &savedDSV);

            ID3D11BlendState* savedBS = nullptr;
            FLOAT savedBlendFactor[4] = {};
            UINT  savedSampleMask = 0xFFFFFFFF;
            pCtx->OMGetBlendState(&savedBS, savedBlendFactor, &savedSampleMask);

            ID3D11DepthStencilState* savedDSS = nullptr;
            UINT savedStencilRef = 0;
            pCtx->OMGetDepthStencilState(&savedDSS, &savedStencilRef);

            ID3D11RasterizerState* savedRS = nullptr;
            pCtx->RSGetState(&savedRS);

            UINT numVPs = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
            D3D11_VIEWPORT savedVPs[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE] = {};
            pCtx->RSGetViewports(&numVPs, savedVPs);

            D3D11_PRIMITIVE_TOPOLOGY savedTopo = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
            pCtx->IAGetPrimitiveTopology(&savedTopo);

            ID3D11InputLayout* savedIL = nullptr;
            pCtx->IAGetInputLayout(&savedIL);

            ID3D11VertexShader*   savedVS = nullptr;
            ID3D11PixelShader*    savedPS = nullptr;
            ID3D11GeometryShader* savedGS = nullptr;
            ID3D11HullShader*     savedHS = nullptr;
            ID3D11DomainShader*   savedDS = nullptr;
            pCtx->VSGetShader(&savedVS, nullptr, nullptr);
            pCtx->PSGetShader(&savedPS, nullptr, nullptr);
            pCtx->GSGetShader(&savedGS, nullptr, nullptr);
            pCtx->HSGetShader(&savedHS, nullptr, nullptr);
            pCtx->DSGetShader(&savedDS, nullptr, nullptr);

            ID3D11ShaderResourceView* savedPSSRVs[2] = {};
            pCtx->PSGetShaderResources(0, 2, savedPSSRVs);

            ID3D11Buffer* savedPSCB0 = nullptr;
            pCtx->PSGetConstantBuffers(0, 1, &savedPSCB0);

            // Update constant buffer
            D3D11_MAPPED_SUBRESOURCE mapped = {};
            if (SUCCEEDED(pCtx->Map(g_gpu.cleanseCB, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
                auto* cb = (CleanseCBData*)mapped.pData;
                cb->strength       = g_cfg.maskStrength;
                cb->depthEps       = g_cfg.depthEpsilon;
                cb->sampleCount    = depthDesc.SampleDesc.Count;
                cb->reverseZ       = g_isReverseZ ? 1u : 0u;
                cb->depthW         = (int32_t)depthDesc.Width;
                cb->depthH         = (int32_t)depthDesc.Height;
                cb->aoW            = (int32_t)aoDesc.Width;
                cb->aoH            = (int32_t)aoDesc.Height;
                cb->dilatePx       = g_cfg.edgeDilatePixels;
                cb->dilateDepthEps = g_cfg.dilateDepthEps;
                cb->visualize      = g_cfg.visualizeMask ? 1u : 0u;
                cb->pad            = 0.0f;
                pCtx->Unmap(g_gpu.cleanseCB, 0);
            }

            // Bind cleanse pass onto SSAOBuffer
            g_inInternalDraw = true;

            D3D11_VIEWPORT vp = { 0.0f, 0.0f, (FLOAT)aoDesc.Width, (FLOAT)aoDesc.Height, 0.0f, 1.0f };
            pCtx->RSSetViewports(1, &vp);
            pCtx->RSSetState(g_gpu.cleanseRS);
            pCtx->OMSetRenderTargets(1, &aoRTV, nullptr);

            const FLOAT zeroBF[4] = { 0, 0, 0, 0 };
            pCtx->OMSetBlendState(g_gpu.cleanseBS, zeroBF, 0xFFFFFFFF);
            pCtx->OMSetDepthStencilState(g_gpu.disabledDSS, 0);

            pCtx->IASetInputLayout(nullptr);
            pCtx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            pCtx->VSSetShader(g_gpu.fullscreenVS, nullptr, 0);
            pCtx->GSSetShader(nullptr, nullptr, 0);
            pCtx->HSSetShader(nullptr, nullptr, 0);
            pCtx->DSSetShader(nullptr, nullptr, 0);

            ID3D11PixelShader* cleansePS = (depthDesc.SampleDesc.Count > 1)
                                         ? g_gpu.cleansePS_MSAA
                                         : g_gpu.cleansePS_Single;
            CallOrig_PSSetShader(pCtx, cleansePS, nullptr, 0);
            pCtx->PSSetConstantBuffers(0, 1, &g_gpu.cleanseCB);

            ID3D11ShaderResourceView* cleanseSRVs[2] = { sceneDepthSRV, g_gpu.faceDepthSRV };
            CallOrig_PSSetShaderResources(pCtx, 0, 2, cleanseSRVs);

            CallOrig_Draw(pCtx, 3, 0);

            // Unbind depth SRVs BEFORE rebinding savedDSV to avoid D3D11 SRV/DSV hazard!
            ID3D11ShaderResourceView* nullSRVs[2] = { nullptr, nullptr };
            CallOrig_PSSetShaderResources(pCtx, 0, 2, nullSRVs);

            // Restore pipeline state
            pCtx->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, savedRTVs, savedDSV);
            pCtx->OMSetBlendState(savedBS, savedBlendFactor, savedSampleMask);
            pCtx->OMSetDepthStencilState(savedDSS, savedStencilRef);
            pCtx->RSSetState(savedRS);
            pCtx->RSSetViewports(numVPs, savedVPs);
            pCtx->IASetPrimitiveTopology(savedTopo);
            pCtx->IASetInputLayout(savedIL);
            pCtx->VSSetShader(savedVS, nullptr, 0);
            CallOrig_PSSetShader(pCtx, savedPS, nullptr, 0);
            pCtx->GSSetShader(savedGS, nullptr, 0);
            pCtx->HSSetShader(savedHS, nullptr, 0);
            pCtx->DSSetShader(savedDS, nullptr, 0);
            CallOrig_PSSetShaderResources(pCtx, 0, 2, savedPSSRVs);
            pCtx->PSSetConstantBuffers(0, 1, &savedPSCB0);

            g_inInternalDraw = false;

            // Release saved COM references
            for (UINT i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i) {
                if (savedRTVs[i]) savedRTVs[i]->Release();
            }
            if (savedDSV)       savedDSV->Release();
            if (savedBS)        savedBS->Release();
            if (savedDSS)       savedDSS->Release();
            if (savedRS)        savedRS->Release();
            if (savedIL)        savedIL->Release();
            if (savedVS)        savedVS->Release();
            if (savedPS)        savedPS->Release();
            if (savedGS)        savedGS->Release();
            if (savedHS)        savedHS->Release();
            if (savedDS)        savedDS->Release();
            if (savedPSSRVs[0]) savedPSSRVs[0]->Release();
            if (savedPSSRVs[1]) savedPSSRVs[1]->Release();
            if (savedPSCB0)     savedPSCB0->Release();
        }
    }

    g_faceDepthNeedsClear = true;
    g_faceDrawsSinceClear = 0;
    return status;
}

// ----------------------------------------------------------------------------
// Executable IAT Hooks (d3d11.dll & GFSDK_SSAO_D3D11.win64.dll)
// ----------------------------------------------------------------------------
using PFN_D3D11CreateDevice = HRESULT(WINAPI*)(
    IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT, const D3D_FEATURE_LEVEL*, UINT,
    UINT, ID3D11Device**, D3D_FEATURE_LEVEL*, ID3D11DeviceContext**);

using PFN_D3D11CreateDeviceAndSwapChain = HRESULT(WINAPI*)(
    IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT, const D3D_FEATURE_LEVEL*, UINT,
    UINT, const DXGI_SWAP_CHAIN_DESC*, IDXGISwapChain**, ID3D11Device**,
    D3D_FEATURE_LEVEL*, ID3D11DeviceContext**);

using PFN_GFSDK_CreateCtx4 = int(__cdecl*)(ID3D11Device*, void**, const void*, const void*);

static PFN_D3D11CreateDevice              Orig_D3D11CreateDevice              = nullptr;
static PFN_D3D11CreateDeviceAndSwapChain  Orig_D3D11CreateDeviceAndSwapChain  = nullptr;
static PFN_GFSDK_CreateCtx4               Orig_GFSDK_SSAO_CreateContext_D3D11 = nullptr;

static HRESULT WINAPI Hook_D3D11CreateDevice(
    IDXGIAdapter* pAdapter, D3D_DRIVER_TYPE DriverType, HMODULE Software, UINT Flags,
    const D3D_FEATURE_LEVEL* pFeatureLevels, UINT FeatureLevels, UINT SDKVersion,
    ID3D11Device** ppDevice, D3D_FEATURE_LEVEL* pFeatureLevel, ID3D11DeviceContext** ppImmediateContext)
{
    HRESULT hr = Orig_D3D11CreateDevice(pAdapter, DriverType, Software, Flags,
                                        pFeatureLevels, FeatureLevels, SDKVersion,
                                        ppDevice, pFeatureLevel, ppImmediateContext);
    if (SUCCEEDED(hr) && ppDevice && *ppDevice) {
        HookD3D11DeviceAndContext(*ppDevice);
    }
    if (SUCCEEDED(hr) && ppImmediateContext && *ppImmediateContext) {
        EnsureContextShadowHooked(*ppImmediateContext);
    }
    return hr;
}

static HRESULT WINAPI Hook_D3D11CreateDeviceAndSwapChain(
    IDXGIAdapter* pAdapter, D3D_DRIVER_TYPE DriverType, HMODULE Software, UINT Flags,
    const D3D_FEATURE_LEVEL* pFeatureLevels, UINT FeatureLevels, UINT SDKVersion,
    const DXGI_SWAP_CHAIN_DESC* pSwapChainDesc, IDXGISwapChain** ppSwapChain,
    ID3D11Device** ppDevice, D3D_FEATURE_LEVEL* pFeatureLevel, ID3D11DeviceContext** ppImmediateContext)
{
    HRESULT hr = Orig_D3D11CreateDeviceAndSwapChain(pAdapter, DriverType, Software, Flags,
                                                    pFeatureLevels, FeatureLevels, SDKVersion,
                                                    pSwapChainDesc, ppSwapChain, ppDevice,
                                                    pFeatureLevel, ppImmediateContext);
    if (SUCCEEDED(hr) && ppDevice && *ppDevice) {
        HookD3D11DeviceAndContext(*ppDevice);
    }
    if (SUCCEEDED(hr) && ppImmediateContext && *ppImmediateContext) {
        EnsureContextShadowHooked(*ppImmediateContext);
    }
    return hr;
}

static int __cdecl Hook_GFSDK_SSAO_CreateContext_D3D11(
    ID3D11Device* pD3DDevice, void** ppContext, const void* pCustomHeap, const void* pHeaderVersion)
{
    if (pD3DDevice) {
        HookD3D11DeviceAndContext(pD3DDevice);
    }
    int status = Orig_GFSDK_SSAO_CreateContext_D3D11(pD3DDevice, ppContext, pCustomHeap, pHeaderVersion);
    if (status == 0 && ppContext && *ppContext) {
        void** aoVtbl = *(void***)(*ppContext);
        PatchVtableSlot(aoVtbl, 1, &Hook_RenderAO, &Orig_RenderAO);
        LogMsg("Hooked GFSDK_SSAO_Context_D3D11 (%p) RenderAO vtable[1]", *ppContext);
    }
    return status;
}

template <typename FnType>
static bool PatchModuleIAT(HMODULE hMod, const char* dllName, const char* funcName, FnType hookFn, FnType* outOrigFn) {
    if (!hMod) return false;
    auto* base = (uint8_t*)hMod;
    auto* dos  = (IMAGE_DOS_HEADER*)base;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
    auto* nt   = (IMAGE_NT_HEADERS*)(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return false;

    const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress || !dir.Size) return false;

    auto* desc = (IMAGE_IMPORT_DESCRIPTOR*)(base + dir.VirtualAddress);
    for (; desc->Name != 0; ++desc) {
        const char* modName = (const char*)(base + desc->Name);
        if (_stricmp(modName, dllName) != 0) continue;

        auto* origThunk = desc->OriginalFirstThunk
                        ? (IMAGE_THUNK_DATA*)(base + desc->OriginalFirstThunk)
                        : nullptr;
        auto* iatThunk  = (IMAGE_THUNK_DATA*)(base + desc->FirstThunk);
        if (!origThunk) continue;

        uintptr_t imgStart = (uintptr_t)base;
        uintptr_t imgEnd   = imgStart + nt->OptionalHeader.SizeOfImage;

        for (; origThunk->u1.AddressOfData != 0; ++origThunk, ++iatThunk) {
            if (IMAGE_SNAP_BY_ORDINAL(origThunk->u1.Ordinal)) continue;
            auto* byName = (IMAGE_IMPORT_BY_NAME*)(base + origThunk->u1.AddressOfData);
            if (strcmp((const char*)byName->Name, funcName) == 0) {
                uintptr_t curFn = (uintptr_t)iatThunk->u1.Function;
                if ((void*)curFn == (void*)hookFn) return true;
                if (curFn == 0 || (curFn >= imgStart && curFn < imgEnd)) return false;
                DWORD oldProt = 0;
                if (VirtualProtect(&iatThunk->u1.Function, sizeof(void*), PAGE_READWRITE, &oldProt)) {
                    if (!*outOrigFn) {
                        *outOrigFn = (FnType)curFn;
                    }
                    iatThunk->u1.Function = (ULONG_PTR)hookFn;
                    VirtualProtect(&iatThunk->u1.Function, sizeof(void*), oldProt, &oldProt);
                    return true;
                }
            }
        }
    }
    return false;
}

static std::atomic<bool> g_iatHooked{false};

static void InstallExeIatHooks() {
    if (g_iatHooked.load(std::memory_order_acquire)) return;
    HMODULE exeMod = GetModuleHandleW(nullptr);
    bool h1 = PatchModuleIAT(exeMod, "d3d11.dll", "D3D11CreateDevice",
                             &Hook_D3D11CreateDevice, &Orig_D3D11CreateDevice);
    bool h2 = PatchModuleIAT(exeMod, "d3d11.dll", "D3D11CreateDeviceAndSwapChain",
                             &Hook_D3D11CreateDeviceAndSwapChain, &Orig_D3D11CreateDeviceAndSwapChain);
    bool h3 = PatchModuleIAT(exeMod, "GFSDK_SSAO_D3D11.win64.dll", "GFSDK_SSAO_CreateContext_D3D11",
                             &Hook_GFSDK_SSAO_CreateContext_D3D11, &Orig_GFSDK_SSAO_CreateContext_D3D11);
    if ((h1 || h2) && h3) {
        g_iatHooked.store(true, std::memory_order_release);
    }
    LogMsg("IAT hooks installed on EXE (%p): D3D11CreateDevice=%d, D3D11CreateDeviceAndSwapChain=%d, GFSDK_SSAO_CreateContext_D3D11=%d",
           exeMod, (int)h1, (int)h2, (int)h3);
}

// ----------------------------------------------------------------------------
// DllMain Entry Point (Loader-Lock Safe: Zero LoadLibrary Calls!)
// ----------------------------------------------------------------------------
BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID) {
    if (ul_reason_for_call == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hModule);

        GetModuleFileNameW(hModule, g_dllDir, MAX_PATH);
        wchar_t* slash = wcsrchr(g_dllDir, L'\\');
        if (slash) *slash = 0;

        swprintf(g_iniPath, MAX_PATH, L"%s\\hbao_face_fix.ini", g_dllDir);
        swprintf(g_logPath, MAX_PATH, L"%s\\hbao_face_fix.log", g_dllDir);

        LoadConfig();
        if (g_cfg.logging) {
            FILE* f = _wfopen(g_logPath, L"w");
            if (f) {
                fprintf(f, "=== Trails of Cold Steel IV - Face HBAO+ & MSAA Fix Initialized ===\n");
                fclose(f);
            }
        }
        LogMsg("Config loaded: HbaoFaceFix=%d (MaskStrength=%.2f, DepthEps=%.7f, ToggleKey=0x%X), MsaaGroundFix=%d (FixAllPostFx=%d, ToggleKey=0x%X), MouseCamFix=%d (ToggleKey=0x%X, NoInertia=%d, NoSmooth=%d, SmoothMs=%.1f, Yaw=%.2f, Pitch=%.2f)",
               (int)g_cfg.enabled, g_cfg.maskStrength, g_cfg.depthEpsilon, g_cfg.toggleKey,
               (int)g_cfg.msaaGroundFix, (int)g_cfg.msaaFixAllPostFxDepth, g_cfg.msaaGroundToggleKey,
               (int)g_cfg.mouseCamFix, g_cfg.mouseCamToggleKey,
               (int)g_cfg.mouseNoInertia, (int)g_cfg.mouseNoSmoothing,
               g_cfg.mouseRotationSmoothMs, g_cfg.mouseYawScale, g_cfg.mousePitchScale);

        InstallExeIatHooks();
    }
    return TRUE;
}
