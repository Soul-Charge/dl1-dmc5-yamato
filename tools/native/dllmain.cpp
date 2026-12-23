#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <cstdio>
#include <cstring>

#include "config.h"
#include "yamato_profile.h"
#include "yamato_combat.h"
#include "yamato_progression.h"
#include "yamato_renderer.h"
#include "yamato_vfs_coexist.h"

#ifndef YAMATO_BUILD_REV
#define YAMATO_BUILD_REV local
#endif
#define YAMATO_STRINGIFY_IMPL(x) #x
#define YAMATO_STRINGIFY(x) YAMATO_STRINGIFY_IMPL(x)

extern "C" {
FARPROC g_acmProcs[42] = {};
}

namespace {

HMODULE g_realMsacm     = nullptr;
bool    g_isGameProcess = false;

const char* const kAcmExportNames[42] = {
    "acmDriverAddA",           "acmDriverAddW",           "acmDriverClose",
    "acmDriverDetailsA",       "acmDriverDetailsW",       "acmDriverEnum",
    "acmDriverID",             "acmDriverMessage",        "acmDriverOpen",
    "acmDriverPriority",       "acmDriverRemove",         "acmFilterChooseA",
    "acmFilterChooseW",        "acmFilterDetailsA",       "acmFilterDetailsW",
    "acmFilterEnumA",          "acmFilterEnumW",          "acmFilterTagDetailsA",
    "acmFilterTagDetailsW",    "acmFilterTagEnumA",       "acmFilterTagEnumW",
    "acmFormatChooseA",        "acmFormatChooseW",        "acmFormatDetailsA",
    "acmFormatDetailsW",       "acmFormatEnumA",          "acmFormatEnumW",
    "acmFormatSuggest",        "acmFormatTagDetailsA",    "acmFormatTagDetailsW",
    "acmFormatTagEnumA",       "acmFormatTagEnumW",       "acmGetVersion",
    "acmMetrics",              "acmStreamClose",          "acmStreamConvert",
    "acmStreamMessage",        "acmStreamOpen",           "acmStreamPrepareHeader",
    "acmStreamReset",          "acmStreamSize",           "acmStreamUnprepareHeader"
};

extern "C" DWORD WINAPI FallbackAcmStub() {
    return 1; // MMSYSERR_ERROR
}

void InitMsacmProxy() {
    if (g_realMsacm) return;
    wchar_t sysDir[MAX_PATH] = {};
    UINT n = GetSystemDirectoryW(sysDir, MAX_PATH);
    if (n > 0 && n < MAX_PATH - 20) {
        wcscat(sysDir, L"\\msacm32.dll");
        g_realMsacm = LoadLibraryW(sysDir);
    }
    for (int i = 0; i < 42; ++i) {
        FARPROC fn = g_realMsacm ? GetProcAddress(g_realMsacm, kAcmExportNames[i]) : nullptr;
        g_acmProcs[i] = fn ? fn : reinterpret_cast<FARPROC>(reinterpret_cast<void*>(&FallbackAcmStub));
    }
}

bool IsDyingLightExe() {
    char exePath[MAX_PATH] = {};
    if (!GetModuleFileNameA(nullptr, exePath, MAX_PATH)) return false;
    const char* base = std::strrchr(exePath, '\\');
    base = base ? (base + 1) : exePath;
    return _stricmp(base, "DyingLightGame.exe") == 0;
}

DWORD WINAPI InitThreadProc(LPVOID) {
    char gameDir[MAX_PATH] = {};
    GetModuleFileNameA(nullptr, gameDir, MAX_PATH);
    char* slash = std::strrchr(gameDir, '\\');
    if (slash) *slash = '\0';

    LogInit(gameDir);
    LogMsg("Loaded via msacm32.dll proxy in: %s", gameDir);
    LogMsg("YamatoBuild revision=" YAMATO_STRINGIFY(YAMATO_BUILD_REV));
    // Resolve before any fixed-address access. Do not wait for D3D here:
    // the coexistence hook needs to precede InitializeGameScript.
    HMODULE engine = nullptr, game = nullptr;
    const auto deadline = GetTickCount64() + 16000;
    do {
        engine = GetModuleHandleW(L"engine_x64_rwdi.dll");
        game = GetModuleHandleW(L"gamedll_x64_rwdi.dll");
        if (engine && game) break;
        Sleep(1);
    } while (GetTickCount64() < deadline);
    const auto engineHash = YamatoProfile::ModuleHash(engine);
    const auto gameHash = YamatoProfile::ModuleHash(game);
    const auto build = YamatoProfile::Identify(engineHash, gameHash);
    LogMsg("YamatoProfile=%s engine=%.12s game=%.12s", YamatoProfile::Name(build),
           engineHash.c_str(), gameHash.c_str());
    if (build == YamatoProfile::Build::Unknown ||
        engine != GetModuleHandleW(L"engine_x64_rwdi.dll") ||
        game != GetModuleHandleW(L"gamedll_x64_rwdi.dll")) {
        LogMsg("Unsupported or unreadable DLL pair; no Yamato hooks installed");
        return 0;
    }
    YamatoProfile::active = build;
    YamatoVfsCoexist::InstallEarlyHook(gameDir);
    LoadConfig();
    while (!GetModuleHandleW(L"rd3d11_x64_rwdi.dll") && GetTickCount64() < deadline)
        Sleep(100);
    // Wait 1350ms so avifil32.dll (500ms) and winmm.dll (800ms) finish installing prologues first,
    // enabling ChainDetour64 to chain onto shared functions with 100% determinism!
    Sleep(1350);

    YamatoCombat::Install();
    YamatoRenderer::Install();

    LogMsg("Init complete: wmcAct=%d wtcAct=%d anim=%d dur=%d overlay=%d",
           g_state.hookWmcActionOk ? 1 : 0,
           g_state.hookWtcActionOk ? 1 : 0,
           g_state.hookAnimOk ? 1 : 0,
           g_state.hookDurabilityOk ? 1 : 0,
           g_state.hookOverlayOk ? 1 : 0);
    return 0;
}

} // namespace

// Zero-overhead x64 tail-jump thunks preserving all integer/XMM registers & stack args
#define DEFINE_ACM_THUNK(idx, name) \
    __asm__( \
        ".globl Proxy_" #name "\n\t" \
        ".def Proxy_" #name "; .scl 2; .type 32; .endef\n" \
        "Proxy_" #name ":\n\t" \
        "jmp *g_acmProcs+" #idx "*8(%rip)\n\t" \
    );

DEFINE_ACM_THUNK(0,  acmDriverAddA)
DEFINE_ACM_THUNK(1,  acmDriverAddW)
DEFINE_ACM_THUNK(2,  acmDriverClose)
DEFINE_ACM_THUNK(3,  acmDriverDetailsA)
DEFINE_ACM_THUNK(4,  acmDriverDetailsW)
DEFINE_ACM_THUNK(5,  acmDriverEnum)
DEFINE_ACM_THUNK(6,  acmDriverID)
DEFINE_ACM_THUNK(7,  acmDriverMessage)
DEFINE_ACM_THUNK(8,  acmDriverOpen)
DEFINE_ACM_THUNK(9,  acmDriverPriority)
DEFINE_ACM_THUNK(10, acmDriverRemove)
DEFINE_ACM_THUNK(11, acmFilterChooseA)
DEFINE_ACM_THUNK(12, acmFilterChooseW)
DEFINE_ACM_THUNK(13, acmFilterDetailsA)
DEFINE_ACM_THUNK(14, acmFilterDetailsW)
DEFINE_ACM_THUNK(15, acmFilterEnumA)
DEFINE_ACM_THUNK(16, acmFilterEnumW)
DEFINE_ACM_THUNK(17, acmFilterTagDetailsA)
DEFINE_ACM_THUNK(18, acmFilterTagDetailsW)
DEFINE_ACM_THUNK(19, acmFilterTagEnumA)
DEFINE_ACM_THUNK(20, acmFilterTagEnumW)
DEFINE_ACM_THUNK(21, acmFormatChooseA)
DEFINE_ACM_THUNK(22, acmFormatChooseW)
DEFINE_ACM_THUNK(23, acmFormatDetailsA)
DEFINE_ACM_THUNK(24, acmFormatDetailsW)
DEFINE_ACM_THUNK(25, acmFormatEnumA)
DEFINE_ACM_THUNK(26, acmFormatEnumW)
DEFINE_ACM_THUNK(27, acmFormatSuggest)
DEFINE_ACM_THUNK(28, acmFormatTagDetailsA)
DEFINE_ACM_THUNK(29, acmFormatTagDetailsW)
DEFINE_ACM_THUNK(30, acmFormatTagEnumA)
DEFINE_ACM_THUNK(31, acmFormatTagEnumW)
DEFINE_ACM_THUNK(32, acmGetVersion)
DEFINE_ACM_THUNK(33, acmMetrics)
DEFINE_ACM_THUNK(34, acmStreamClose)
DEFINE_ACM_THUNK(35, acmStreamConvert)
DEFINE_ACM_THUNK(36, acmStreamMessage)
DEFINE_ACM_THUNK(37, acmStreamOpen)
DEFINE_ACM_THUNK(38, acmStreamPrepareHeader)
DEFINE_ACM_THUNK(39, acmStreamReset)
DEFINE_ACM_THUNK(40, acmStreamSize)
DEFINE_ACM_THUNK(41, acmStreamUnprepareHeader)

BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID lpvReserved) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hinst);
        InitMsacmProxy();
        if (IsDyingLightExe()) {
            g_isGameProcess = true;
            HANDLE h = CreateThread(nullptr, 0, InitThreadProc, nullptr, 0, nullptr);
            if (h) CloseHandle(h);
        }
    } else if (reason == DLL_PROCESS_DETACH) {
        const bool isProcessTerm = (lpvReserved != nullptr);
        if (g_isGameProcess) {
            if (!isProcessTerm && YamatoProfile::active != YamatoProfile::Build::Unknown) {
                YamatoRenderer::Uninstall();
                YamatoCombat::Uninstall();
                YamatoVfsCoexist::UninstallEarlyHook();
            }
            YamatoProgression::FlushAndShutdown(isProcessTerm);
            LogFlushAndShutdown(isProcessTerm);
        }
        if (!isProcessTerm && g_realMsacm) {
            FreeLibrary(g_realMsacm);
            g_realMsacm = nullptr;
        }
    }
    return TRUE;
}
