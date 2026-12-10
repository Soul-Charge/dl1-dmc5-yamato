#include "yamato_upgrade_ui.h"
#include "config.h"
#include "yamato_combat.h"
#include "yamato_progression.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace YamatoUpgradeUI {

using namespace YamatoHudDmc5;

namespace {

struct RectF {
    float x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f;
    bool Contains(float px, float py) const {
        return px >= x && px <= (x + w) && py >= y && py <= (y + h);
    }
};

enum class InputEvtKind : uint8_t {
    KeyDown = 0,
    LeftClick,
    Wheel,
    EscEntryClick
};

struct InputEvt {
    InputEvtKind kind = InputEvtKind::KeyDown;
    uint32_t     vk   = 0;
    float        mx   = 0.0f;
    float        my   = 0.0f;
    int          delta = 0;
};

// Window hook, DirectInput8 CMenuLevel isolation & thread-safe synchronization
constexpr UINT       WM_YAMATO_MENU_SYNC     = WM_APP + 0x594D;
constexpr UINT_PTR   kTimerKeepAliveBlockId  = 0x594D01;
constexpr UINT_PTR   kTimerRestoreFailsafeId = 0x594D02;
constexpr uintptr_t  RVA_GAME_GLOBAL_MENULEVEL     = 0x01C16470;
constexpr uintptr_t  RVA_GAME_SCREENID_MENU_INGAME = 0x01BA7740;
constexpr uintptr_t  RVA_GAME_SCREENID_MENU_MAIN   = 0x01BA76A4;
constexpr uintptr_t  RVA_ENGINE_GLOBAL_RENDERER    = 0x00A3F3C0;

using FnLevelEnableInputs      = void (__fastcall*)(void* iLevel, bool enable);
using FnLevelClearUIMouseState = void (__fastcall*)(void* iLevel);
using FnLevelSetUICursorPos    = void (__fastcall*)(void* iLevel, const Vec3* pos);
using FnGameAcquireInput       = void (__fastcall*)(void* unusedThis, bool acquire);

CRITICAL_SECTION           g_cs{};
bool                       g_csReady            = false;
std::atomic<HWND>          g_hwnd{nullptr};
std::atomic<WNDPROC>       g_origWndProc{nullptr};
std::atomic<bool>          g_hwndIsUnicode{true};
std::atomic<uintptr_t>     g_gameDllBase{0};
std::atomic<uintptr_t>     g_engineBase{0};
FnLevelEnableInputs        g_fnEnableInputs     = nullptr;
FnLevelClearUIMouseState   g_fnClearUIMouse     = nullptr;
FnLevelSetUICursorPos      g_fnSetUICursorPos   = nullptr;
FnGameAcquireInput         g_fnAcquireInput     = nullptr;
bool                       g_diBlocking         = false;
bool                       g_diUnacquiredByUs   = false;
bool                       g_keepAliveTimerOn   = false;
int                        g_restoreDeferCount  = 0;
uint8_t                    g_savedBlockBit0     = 0;
bool                       g_loggedEscProbeOnce = false;

std::atomic<bool>  g_escBtnVisible{false};
std::atomic<bool>  g_escBtnCanOpen{false};
std::atomic<bool>  g_diUnacquiredAtomic{false};
std::atomic<bool>  g_lbuttonIsDown{false};
std::atomic<bool>  g_swallowNextEscUp{false};
std::atomic<bool>  g_swallowNextLBtnUp{false};
std::atomic<bool>  g_pendingRestoreInputs{false};
std::atomic<float> g_screenW{1920.0f};
std::atomic<float> g_screenH{1080.0f};
std::atomic<bool>  g_mouseValid{false};

RectF             g_escBtnRect{};
float             g_mouseX            = 960.0f;
float             g_mouseY            = 540.0f;
std::vector<InputEvt> g_inputQueue;

// Unified GetAsyncKeyState edge poller state (Render thread only; immune to DI8 DISCL_EXCLUSIVE & Chinese IME VK_PROCESSKEY!)
constexpr int kNumPolledNavKeys = 17;
const uint32_t kPolledNavVKs[kNumPolledNavKeys] = {
    '1', '2', '3', '4', '5',
    VK_UP, VK_DOWN, VK_LEFT, VK_RIGHT,
    'W', 'S', 'A', 'D',
    'R', VK_RETURN, VK_SPACE, VK_BACK
};
bool g_prevPollLmb  = false;
bool g_prevPollEsc  = false;
bool g_prevPollY    = false;
bool g_prevNavKeys[kNumPolledNavKeys] = {};
bool g_wasUiOpenPrevFrame = false;

// Upgrade UI state (Render thread only)
// Left sidebar categories: 0=Body, 1=MirageDmg, 2=MirageSkills, 3=DT, 4=Other (Spatial Portal),
//                         5=Blue Orb MaxHP Expansion (BalanceRevision=3)
constexpr int     kCategoryCount     = 6;
constexpr int     kCatOther          = 4;
constexpr int     kCatBlueHp         = 5;
// Local alias for the Spatial Portal unlock bit (bit4 of unlockedSkillsMask).
constexpr uint32_t kSkillMaskPortal  = YamatoProgression::kSkillBitPortal;
int               g_selectedCategory  = 0;
int               g_selectedSkill     = 0;     // 0..3 within Category 2
int               g_focusColumn       = 0;     // 0=Left sidebar, 1=Right panel
float             g_animClockSec      = 0.0f;
float             g_openFadeT         = 0.0f;
float             g_purchasePulseT    = 0.0f;  // 0..1 bright ice-cyan flash on successful upgrade
float             g_denyPulseT        = 0.0f;  // 0..1 crimson shake/flash on insufficient orbs
float             g_orbCounterPulseT  = 0.0f;
std::wstring      g_feedbackMsg;
bool              g_feedbackIsError   = false;
bool              g_feedbackIsSuccess = false;
float             g_feedbackTimerSec  = 0.0f;
float             g_shrineHintTimer   = 0.0f;  // shown on ESC menu if Yamato not yet owned
bool              g_resetAllArmed     = false; // two-step confirmation for Reset All Upgrades
float             g_resetAllArmTimer  = 0.0f;

void DisarmResetAll() {
    g_resetAllArmed    = false;
    g_resetAllArmTimer = 0.0f;
}

bool              g_useChineseUi      = true;
bool              g_localeChecked     = false;

void EnsureCs() {
    if (!g_csReady) {
        InitializeCriticalSection(&g_cs);
        g_csReady = true;
    }
}

bool IsReadableMem(const void* ptr, size_t bytes) {
    if (!ptr || reinterpret_cast<uintptr_t>(ptr) < 0x10000ULL) return false;
    MEMORY_BASIC_INFORMATION mbi{};
    if (!VirtualQuery(ptr, &mbi, sizeof(mbi))) return false;
    if (mbi.State != MEM_COMMIT) return false;
    DWORD p = mbi.Protect & 0xFFu;
    if (p == PAGE_NOACCESS || (mbi.Protect & PAGE_GUARD)) return false;
    uintptr_t endReq = reinterpret_cast<uintptr_t>(ptr) + bytes;
    uintptr_t endReg = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    return endReq <= endReg;
}

bool IsWritableMem(const void* ptr, size_t bytes) {
    if (!ptr || reinterpret_cast<uintptr_t>(ptr) < 0x10000ULL) return false;
    MEMORY_BASIC_INFORMATION mbi{};
    if (!VirtualQuery(ptr, &mbi, sizeof(mbi))) return false;
    if (mbi.State != MEM_COMMIT || (mbi.Protect & PAGE_GUARD)) return false;
    DWORD p = mbi.Protect & 0xFFu;
    bool writable = (p == PAGE_READWRITE || p == PAGE_WRITECOPY ||
                     p == PAGE_EXECUTE_READWRITE || p == PAGE_EXECUTE_WRITECOPY);
    if (!writable) return false;
    uintptr_t endReq = reinterpret_cast<uintptr_t>(ptr) + bytes;
    uintptr_t endReg = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    return endReq <= endReg;
}

void EnsureModuleBases() {
    if (g_gameDllBase.load(std::memory_order_acquire) == 0) {
        uintptr_t gb = reinterpret_cast<uintptr_t>(GetModuleHandleA("gamedll_x64_rwdi.dll"));
        if (gb) g_gameDllBase.store(gb, std::memory_order_release);
    }
    if (g_engineBase.load(std::memory_order_acquire) == 0) {
        uintptr_t eb = reinterpret_cast<uintptr_t>(GetModuleHandleA("engine_x64_rwdi.dll"));
        if (eb) g_engineBase.store(eb, std::memory_order_release);
    }
}

void EnsureEngineMenuExports() {
    EnsureModuleBases();
    uintptr_t eb = g_engineBase.load(std::memory_order_acquire);
    if (eb && (!g_fnEnableInputs || !g_fnClearUIMouse || !g_fnAcquireInput || !g_fnSetUICursorPos)) {
        HMODULE hEngine = reinterpret_cast<HMODULE>(eb);
        if (!g_fnEnableInputs) {
            g_fnEnableInputs = reinterpret_cast<FnLevelEnableInputs>(
                reinterpret_cast<void*>(GetProcAddress(hEngine, "?EnableInputs@ILevel@@QEAAX_N@Z")));
        }
        if (!g_fnClearUIMouse) {
            g_fnClearUIMouse = reinterpret_cast<FnLevelClearUIMouseState>(
                reinterpret_cast<void*>(GetProcAddress(hEngine, "?ClearUIMouseState@ILevel@@QEAAXXZ")));
        }
        if (!g_fnSetUICursorPos) {
            g_fnSetUICursorPos = reinterpret_cast<FnLevelSetUICursorPos>(
                reinterpret_cast<void*>(GetProcAddress(hEngine, "?SetUICursorPos@ILevel@@QEAAXAEBVvec3@@@Z")));
        }
        if (!g_fnAcquireInput) {
            g_fnAcquireInput = reinterpret_cast<FnGameAcquireInput>(
                reinterpret_cast<void*>(GetProcAddress(hEngine, "?AcquireInput@IGame@@QEAAX_N@Z")));
        }
    }
}

void GetEngineViewportDims(float screenW, float screenH, float& outVpW, float& outVpH) {
    outVpW = screenW;
    outVpH = screenH;
    uintptr_t eb = g_engineBase.load(std::memory_order_acquire);
    if (!eb) return;
    void* const* rdrSlot = reinterpret_cast<void* const*>(eb + RVA_ENGINE_GLOBAL_RENDERER);
    if (!IsReadableMem(rdrSlot, sizeof(void*))) return;
    const uint8_t* rdr = reinterpret_cast<const uint8_t*>(*rdrSlot);
    if (!IsReadableMem(rdr, 0xD0)) return;
    int32_t vpW = *reinterpret_cast<const int32_t*>(rdr + 0xC8);
    int32_t vpH = *reinterpret_cast<const int32_t*>(rdr + 0xCC);
    if (vpW > 64 && vpW <= 16384 && vpH > 64 && vpH <= 16384) {
        outVpW = static_cast<float>(vpW);
        outVpH = static_cast<float>(vpH);
    }
}

// Reads DL1's live orange XUI cursor position (CUIManager +0x1F0/+0x1F4) & button mask (+0x1FC).
// Required on ESC pause menu because DL1 acquires mouse with DISCL_EXCLUSIVE, freezing Win32 cursor & WndProc mouse msgs!
bool TryReadEngineXuiCursor(float screenW, float screenH, float& outX, float& outY, uint32_t& outBtns) {
    EnsureModuleBases();
    uintptr_t gb = g_gameDllBase.load(std::memory_order_acquire);
    if (!gb) return false;
    void* const* mlSlot = reinterpret_cast<void* const*>(gb + RVA_GAME_GLOBAL_MENULEVEL);
    if (!IsReadableMem(mlSlot, sizeof(void*))) return false;
    const uint8_t* ml = reinterpret_cast<const uint8_t*>(*mlSlot);
    if (!IsReadableMem(ml, 0x10)) return false;
    const uint8_t* cLevel = *reinterpret_cast<const uint8_t* const*>(ml + 0x08);
    if (!IsReadableMem(cLevel, 0x570)) return false;
    const uint8_t* uiMgr = *reinterpret_cast<const uint8_t* const*>(cLevel + 0x568);
    if (!IsReadableMem(uiMgr, 0x208)) return false;

    float x = *reinterpret_cast<const float*>(uiMgr + 0x1F0);
    float y = *reinterpret_cast<const float*>(uiMgr + 0x1F4);
    outBtns = *reinterpret_cast<const uint32_t*>(uiMgr + 0x1FC);
    if (!std::isfinite(x) || !std::isfinite(y)) return false;

    float vpW = screenW, vpH = screenH;
    GetEngineViewportDims(screenW, screenH, vpW, vpH);
    if (vpW > 1.0f && vpH > 1.0f) {
        x *= (screenW / vpW);
        y *= (screenH / vpH);
    }
    outX = std::max(0.0f, std::min(screenW, x));
    outY = std::max(0.0f, std::min(screenH, y));
    return true;
}

// Syncs DL1's orange XUI cursor back to our Vergil cursor position on main thread right before closing Upgrade UI
void WriteEngineXuiCursorMainThread(void* ml, float screenX, float screenY) {
    if (!IsReadableMem(ml, 0x10)) return;
    uint8_t* cLevel = *reinterpret_cast<uint8_t* const*>(reinterpret_cast<const uint8_t*>(ml) + 0x08);
    if (!IsReadableMem(cLevel, 0x570)) return;
    uint8_t* uiMgr = *reinterpret_cast<uint8_t* const*>(cLevel + 0x568);
    if (!IsWritableMem(uiMgr + 0x1F0, 16)) return;

    float sw = std::max(1.0f, g_screenW.load(std::memory_order_acquire));
    float sh = std::max(1.0f, g_screenH.load(std::memory_order_acquire));
    float vpW = sw, vpH = sh;
    GetEngineViewportDims(sw, sh, vpW, vpH);

    float xuiX = std::max(1.0f, std::min(vpW, screenX * (vpW / sw)));
    float xuiY = std::max(1.0f, std::min(vpH, screenY * (vpH / sh)));
    if (g_fnSetUICursorPos) {
        Vec3 pos{xuiX, xuiY, 0.0f};
        g_fnSetUICursorPos(ml, &pos);
    } else {
        *reinterpret_cast<float*>(uiMgr + 0x1F0) = xuiX;
        *reinterpret_cast<float*>(uiMgr + 0x1F4) = xuiY;
    }
}

// MUST run strictly on the main window/game thread (Hook_WndProc / UnbindWindow)!
void SyncMenuInputBlockMainThread(bool wantBlock) {
    EnsureEngineMenuExports();
    uintptr_t gb = g_gameDllBase.load(std::memory_order_acquire);
    HWND hwnd    = g_hwnd.load(std::memory_order_acquire);
    bool validWnd = (hwnd != nullptr && IsWindow(hwnd));

    void* ml = nullptr;
    if (gb) {
        void* const* mlSlot = reinterpret_cast<void* const*>(gb + RVA_GAME_GLOBAL_MENULEVEL);
        if (IsReadableMem(mlSlot, sizeof(void*))) {
            void* cand = *mlSlot;
            if (IsReadableMem(cand, 0xB80)) ml = cand;
        }
    }

    if (wantBlock) {
        if (!ml || !g_fnEnableInputs) return;
        uint8_t* maskPtr = reinterpret_cast<uint8_t*>(ml) + 0xB78;

        // Always cancel any pending deferred-restore state (handles rapid ESC-close -> click-reopen!)
        g_pendingRestoreInputs.store(false, std::memory_order_release);
        g_restoreDeferCount = 0;
        if (!g_diBlocking) {
            g_savedBlockBit0 = (*maskPtr) & 0x01u;
            if (g_fnClearUIMouse) g_fnClearUIMouse(ml);
            g_diBlocking = true;
        }
        if (validWnd) {
            KillTimer(hwnd, kTimerRestoreFailsafeId);
            if (!g_keepAliveTimerOn) {
                SetTimer(hwnd, kTimerKeepAliveBlockId, 50, nullptr);
                g_keepAliveTimerOn = true;
            }
        }
        *maskPtr |= 0x01u;
        g_fnEnableInputs(ml, false);

        // Unacquire DirectInput8 DISCL_EXCLUSIVE via official engine export IGame::AcquireInput(false)
        // so Win32 mouse movement, wheel, and cursor work smoothly inside our full-screen Upgrade UI!
        if (g_fnAcquireInput) {
            g_fnAcquireInput(nullptr, false);
            if (!g_diUnacquiredByUs) {
                float seedX = 960.0f, seedY = 540.0f;
                EnterCriticalSection(&g_cs);
                seedX = g_mouseX;
                seedY = g_mouseY;
                LeaveCriticalSection(&g_cs);

                if (validWnd && GetForegroundWindow() == hwnd) {
                    RECT rc{};
                    if (GetClientRect(hwnd, &rc)) {
                        float cw = static_cast<float>(std::max<LONG>(1, rc.right - rc.left));
                        float ch = static_cast<float>(std::max<LONG>(1, rc.bottom - rc.top));
                        float sw = std::max(1.0f, g_screenW.load(std::memory_order_acquire));
                        float sh = std::max(1.0f, g_screenH.load(std::memory_order_acquire));
                        POINT pt{};
                        pt.x = static_cast<LONG>(std::lround(seedX * (cw / sw)));
                        pt.y = static_cast<LONG>(std::lround(seedY * (ch / sh)));
                        if (ClientToScreen(hwnd, &pt)) {
                            SetCursorPos(pt.x, pt.y);
                        }
                    }
                    SetCursor(nullptr);
                }
                g_diUnacquiredByUs = true;
                g_diUnacquiredAtomic.store(true, std::memory_order_release);
            }
        }
    } else if (g_diBlocking || g_diUnacquiredByUs || g_keepAliveTimerOn || g_pendingRestoreInputs.load(std::memory_order_acquire)) {
        g_diUnacquiredAtomic.store(false, std::memory_order_release);

        if (ml && g_diBlocking) {
            float lastMx = 960.0f, lastMy = 540.0f;
            EnterCriticalSection(&g_cs);
            lastMx = g_mouseX;
            lastMy = g_mouseY;
            LeaveCriticalSection(&g_cs);

            WriteEngineXuiCursorMainThread(ml, lastMx, lastMy);

            uint8_t* maskPtr = reinterpret_cast<uint8_t*>(ml) + 0xB78;
            if (g_savedBlockBit0 == 0) {
                *maskPtr &= static_cast<uint8_t>(~0x01u);
            }
            if (g_fnClearUIMouse) g_fnClearUIMouse(ml);
            if (g_fnEnableInputs) g_fnEnableInputs(ml, true);
        }
        g_diBlocking = false;
        g_keepAliveTimerOn = false;
        g_restoreDeferCount = 0;
        g_pendingRestoreInputs.store(false, std::memory_order_release);

        if (validWnd) {
            KillTimer(hwnd, kTimerKeepAliveBlockId);
            KillTimer(hwnd, kTimerRestoreFailsafeId);
        }
        if (g_diUnacquiredByUs) {
            g_diUnacquiredByUs = false;
            if (g_fnAcquireInput && validWnd && GetForegroundWindow() == hwnd) {
                g_fnAcquireInput(nullptr, true);
            }
        }
    }
}

void BeginDeferredRestoreMainThread(HWND hwnd, UINT pollMs = 20) {
    g_pendingRestoreInputs.store(true, std::memory_order_release);
    g_restoreDeferCount = 0;
    if (hwnd && IsWindow(hwnd)) {
        KillTimer(hwnd, kTimerKeepAliveBlockId);
        g_keepAliveTimerOn = false;
        SetTimer(hwnd, kTimerRestoreFailsafeId, pollMs, nullptr);
    } else {
        SyncMenuInputBlockMainThread(false);
    }
}

bool ShouldUseChineseUi() {
    if (!g_localeChecked) {
        g_localeChecked = true;
        LANGID lang = GetUserDefaultUILanguage();
        g_useChineseUi = (PRIMARYLANGID(lang) == LANG_CHINESE);
    }
    return g_useChineseUi;
}

void ClientToScreenBuf(HWND hwnd, int cx, int cy, float& outX, float& outY) {
    RECT rc{};
    if (hwnd && GetClientRect(hwnd, &rc)) {
        float cw = static_cast<float>(std::max<LONG>(1, rc.right - rc.left));
        float ch = static_cast<float>(std::max<LONG>(1, rc.bottom - rc.top));
        float sw = g_screenW.load(std::memory_order_acquire);
        float sh = g_screenH.load(std::memory_order_acquire);
        outX = static_cast<float>(cx) * (sw / cw);
        outY = static_cast<float>(cy) * (sh / ch);
    } else {
        outX = static_cast<float>(cx);
        outY = static_cast<float>(cy);
    }
}

bool IsPrimaryMouseAsyncDown() {
    int vk = GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON;
    return (GetAsyncKeyState(vk) & 0x8000) != 0;
}

LRESULT CallOrigWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    WNDPROC orig = g_origWndProc.load(std::memory_order_acquire);
    bool isUni   = g_hwndIsUnicode.load(std::memory_order_acquire);
    if (!orig) {
        return isUni ? DefWindowProcW(hwnd, msg, wp, lp) : DefWindowProcA(hwnd, msg, wp, lp);
    }
    return isUni
        ? CallWindowProcW(orig, hwnd, msg, wp, lp)
        : CallWindowProcA(orig, hwnd, msg, wp, lp);
}

LRESULT CALLBACK Hook_WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    // Pre-loader-lock exit flush: when the main game window closes or destroys (Alt+F4 / Quit to Desktop),
    // synchronously persist any debounced combat orb gains and drain logs BEFORE ExitProcess / DLL_PROCESS_DETACH!
    if (msg == WM_CLOSE || msg == WM_DESTROY || msg == WM_ENDSESSION) {
        if (msg != WM_ENDSESSION || wp != FALSE) {
            YamatoProgression::SaveProgressionAtomic();
            LogFlushPending();
        }
        if (msg == WM_DESTROY && g_upgradeUiOpen.exchange(false, std::memory_order_acq_rel)) {
            g_state.upgradeUiOpen = false;
            SyncMenuInputBlockMainThread(false);
        }
        return CallOrigWndProc(hwnd, msg, wp, lp);
    }

    // Track physical mouse button state so we never leave stale swallow flags across frames
    if (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK) {
        g_lbuttonIsDown.store(true, std::memory_order_release);
    } else if (msg == WM_LBUTTONUP) {
        g_lbuttonIsDown.store(false, std::memory_order_release);
    }

    // Handle main-thread DirectInput8 isolation sync messages & anti-deadlock timers
    if (msg == WM_YAMATO_MENU_SYNC) {
        bool wantOpen = g_upgradeUiOpen.load(std::memory_order_acquire);
        if (wantOpen) {
            SyncMenuInputBlockMainThread(true);
        } else if (wp == 1) {
            // Immediate restore requested (e.g. ForceClose / external menu exit)
            g_swallowNextLBtnUp.store(false, std::memory_order_release);
            g_swallowNextEscUp.store(false, std::memory_order_release);
            SyncMenuInputBlockMainThread(false);
        } else {
            // Closed via ESC or click on [ESC 返回]: poll every 20ms and restore DI8 the instant ESC & LMB are released!
            if (g_lbuttonIsDown.load(std::memory_order_acquire)) {
                g_swallowNextLBtnUp.store(true, std::memory_order_release);
            }
            BeginDeferredRestoreMainThread(hwnd, 20);
        }
        return 0;
    }
    if (msg == WM_TIMER) {
        if (wp == kTimerKeepAliveBlockId) {
            if (g_upgradeUiOpen.load(std::memory_order_acquire)) {
                SyncMenuInputBlockMainThread(true);
            } else if (!g_pendingRestoreInputs.load(std::memory_order_acquire)) {
                SyncMenuInputBlockMainThread(false);
            }
            return 0;
        }
        if (wp == kTimerRestoreFailsafeId) {
            if (!g_upgradeUiOpen.load(std::memory_order_acquire)) {
                bool escHeld = (GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0;
                bool lmbHeld = IsPrimaryMouseAsyncDown();
                // Wait until both ESC and LMB are released (up to 48 * 20ms = 960ms hard cap) so DL1 pause menu never unpauses or misclicks!
                if ((escHeld || lmbHeld) && g_restoreDeferCount < 48) {
                    ++g_restoreDeferCount;
                    return 0;
                }
                KillTimer(hwnd, kTimerRestoreFailsafeId);
                g_restoreDeferCount = 0;
                g_swallowNextEscUp.store(false, std::memory_order_release);
                g_swallowNextLBtnUp.store(false, std::memory_order_release);
                SyncMenuInputBlockMainThread(false);
            } else {
                KillTimer(hwnd, kTimerRestoreFailsafeId);
            }
            return 0;
        }
    }
    if (msg == WM_ACTIVATE) {
        LRESULT actRes = CallOrigWndProc(hwnd, msg, wp, lp);
        if (LOWORD(wp) == WA_INACTIVE) {
            if (g_diBlocking && !g_upgradeUiOpen.load(std::memory_order_acquire)) {
                SyncMenuInputBlockMainThread(false);
            }
        } else if (g_upgradeUiOpen.load(std::memory_order_acquire)) {
            // DL1's WndProc (0x235758) re-acquires DirectInput8 on WA_ACTIVE; immediately re-unacquire for Upgrade UI!
            g_diUnacquiredByUs = false;
            SyncMenuInputBlockMainThread(true);
        }
        return actRes;
    }

    // Always swallow orphaned release events from our own open/close transitions
    if (msg == WM_KEYUP && wp == VK_ESCAPE && g_swallowNextEscUp.exchange(false)) {
        if (g_pendingRestoreInputs.load(std::memory_order_acquire) &&
            !g_upgradeUiOpen.load(std::memory_order_acquire) &&
            !IsPrimaryMouseAsyncDown()) {
            SyncMenuInputBlockMainThread(false);
        }
        return 0;
    }
    if (msg == WM_LBUTTONUP && g_swallowNextLBtnUp.exchange(false)) {
        if (g_pendingRestoreInputs.load(std::memory_order_acquire) &&
            !g_upgradeUiOpen.load(std::memory_order_acquire) &&
            ((GetAsyncKeyState(VK_ESCAPE) & 0x8000) == 0)) {
            SyncMenuInputBlockMainThread(false);
        }
        return 0;
    }

    const bool uiOpen = g_upgradeUiOpen.load(std::memory_order_acquire);

    if (uiOpen) {
        // Reinforce main-thread DirectInput8 isolation & unacquire while full-screen Upgrade UI is open
        if (!g_diBlocking || !g_diUnacquiredByUs || !g_keepAliveTimerOn || g_pendingRestoreInputs.load(std::memory_order_acquire)) {
            SyncMenuInputBlockMainThread(true);
        }

        // Hide Windows white arrow inside client rect so only our crisp DMC5 Vergil cursor draws
        if (msg == WM_SETCURSOR && LOWORD(lp) == HTCLIENT) {
            SetCursor(nullptr);
            return TRUE;
        }

        // Keep Alt+F4 and Alt+Tab working normally
        if (msg == WM_SYSKEYDOWN && (wp == VK_F4 || wp == VK_TAB)) {
            return CallOrigWndProc(hwnd, msg, wp, lp);
        }

        // Block Chinese Pinyin IME composition/candidate popups while Upgrade UI is open
        if ((msg >= WM_IME_STARTCOMPOSITION && msg <= WM_IME_KEYLAST) ||
            (msg >= WM_IME_SETCONTEXT && msg <= WM_IME_KEYUP)) {
            return 0;
        }

        switch (msg) {
            case WM_MOUSEMOVE: {
                float mx = 0.0f, my = 0.0f;
                ClientToScreenBuf(hwnd, static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp)), mx, my);
                EnterCriticalSection(&g_cs);
                g_mouseX = mx;
                g_mouseY = my;
                LeaveCriticalSection(&g_cs);
                g_mouseValid.store(true, std::memory_order_release);
                SetCursor(nullptr);
                return 0;
            }
            case WM_LBUTTONDOWN:
            case WM_LBUTTONDBLCLK: {
                float mx = 0.0f, my = 0.0f;
                ClientToScreenBuf(hwnd, static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp)), mx, my);
                EnterCriticalSection(&g_cs);
                g_mouseX = mx;
                g_mouseY = my;
                LeaveCriticalSection(&g_cs);
                g_mouseValid.store(true, std::memory_order_release);
                // Discrete click edge is driven by unified GetAsyncKeyState poller in UpdateAndRender (zero double-click!)
                return 0;
            }
            case WM_LBUTTONUP:
            case WM_RBUTTONDOWN:
            case WM_RBUTTONUP:
            case WM_RBUTTONDBLCLK:
            case WM_MBUTTONDOWN:
            case WM_MBUTTONUP:
                return 0;

            case WM_MOUSEWHEEL: {
                int delta = GET_WHEEL_DELTA_WPARAM(wp);
                EnterCriticalSection(&g_cs);
                g_inputQueue.push_back({InputEvtKind::Wheel, 0, g_mouseX, g_mouseY, delta});
                LeaveCriticalSection(&g_cs);
                return 0;
            }

            case WM_KEYDOWN: {
                if (wp == VK_ESCAPE) {
                    if (g_upgradeUiOpen.exchange(false, std::memory_order_acq_rel)) {
                        g_state.upgradeUiOpen = false;
                        g_swallowNextEscUp.store(true, std::memory_order_release);
                        BeginDeferredRestoreMainThread(hwnd, 20);
                        YamatoCombat::PlayUiMoveSfx();
                    }
                    return 0;
                }
                // Exclusively swallow all keys while Upgrade UI is open (discrete edges polled via GetAsyncKeyState to bypass IME VK_PROCESSKEY)
                return 0;
            }
            case WM_KEYUP:
            case WM_CHAR:
            case WM_DEADCHAR:
            case WM_SYSKEYDOWN:
            case WM_SYSKEYUP:
                return 0;

            default:
                break;
        }
        return CallOrigWndProc(hwnd, msg, wp, lp);
    }

    // In windowed/editor mode where WndProc mouse msgs might arrive on ESC menu, swallow clicks inside our button rect
    if (g_escBtnVisible.load(std::memory_order_acquire) && YamatoCombat::IsEscPauseMainPage()) {
        if (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONUP || msg == WM_LBUTTONDBLCLK) {
            float mx = 0.0f, my = 0.0f;
            ClientToScreenBuf(hwnd, static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp)), mx, my);
            bool hit = false;
            EnterCriticalSection(&g_cs);
            hit = g_escBtnRect.Contains(mx, my);
            LeaveCriticalSection(&g_cs);
            if (hit) return 0;
        }
    }

    return CallOrigWndProc(hwnd, msg, wp, lp);
}

void SyncCursorFallback() {
    // Only poll Win32 GetCursorPos AFTER IGame::AcquireInput(false) has unacquired DirectInput8 DISCL_EXCLUSIVE!
    if (!g_diUnacquiredAtomic.load(std::memory_order_acquire)) return;
    HWND hwnd = g_hwnd.load(std::memory_order_acquire);
    if (!hwnd || GetForegroundWindow() != hwnd) return;
    POINT pt{};
    if (GetCursorPos(&pt) && ScreenToClient(hwnd, &pt)) {
        float mx = 0.0f, my = 0.0f;
        ClientToScreenBuf(hwnd, pt.x, pt.y, mx, my);
        EnterCriticalSection(&g_cs);
        g_mouseX = mx;
        g_mouseY = my;
        LeaveCriticalSection(&g_cs);
        g_mouseValid.store(true, std::memory_order_release);
    }
}

void SetFeedback(const std::wstring& msg, bool isSuccess, bool isError) {
    g_feedbackMsg       = msg;
    g_feedbackIsSuccess = isSuccess;
    g_feedbackIsError   = isError;
    g_feedbackTimerSec  = 3.4f;
}

void TriggerPurchaseSuccess(const std::wstring& msg) {
    g_purchasePulseT   = 1.0f;
    g_orbCounterPulseT = 1.0f;
    SetFeedback(msg, true, false);
    YamatoCombat::PlayUiConfirmSfx();
}

void TriggerPurchaseDeny(const std::wstring& msg) {
    g_denyPulseT = 1.0f;
    SetFeedback(msg, false, true);
    YamatoCombat::PlayUiDenySfx();
}

void ExecuteCurrentAction() {
    using namespace YamatoProgression;
    DisarmResetAll();
    UpgradeResult res = UpgradeResult::InvalidArgument;

    if (g_selectedCategory == 0) {
        int64_t deficit = 0;
        if (TryUpgradeBodyDamage(&res, &deficit)) {
            ProgressionSnapshot s = GetProgressionSnapshot();
            wchar_t buf[128];
            std::swprintf(buf, 128, L"强化成功！阎魔刀本体升至 Lv.%d（面板 %ls）",
                          s.yamatoDamageLevel,
                          FormatCommaInt64(static_cast<int64_t>(std::llround(s.currentBodyDamage))).c_str());
            TriggerPurchaseSuccess(buf);
        } else if (res == UpgradeResult::InsufficientRedOrbs) {
            TriggerPurchaseDeny(L"红魔魂石不足，还差 " + FormatCommaInt64(deficit));
        } else if (res == UpgradeResult::AlreadyMaxOrUnlocked) {
            TriggerPurchaseDeny(L"阎魔刀本体已达到终局满级 Lv.12");
        }
    } else if (g_selectedCategory == 1) {
        int64_t deficit = 0;
        if (TryUpgradeMirageDamage(&res, &deficit)) {
            ProgressionSnapshot s = GetProgressionSnapshot();
            wchar_t buf[128];
            std::swprintf(buf, 128, L"强化成功！幻影剑伤害升至 Lv.%d（基准 M=%ls）",
                          s.mirageDamageLevel,
                          FormatCommaInt64(static_cast<int64_t>(std::llround(s.currentMirageDamage))).c_str());
            TriggerPurchaseSuccess(buf);
        } else if (res == UpgradeResult::InsufficientRedOrbs) {
            TriggerPurchaseDeny(L"红魔魂石不足，还差 " + FormatCommaInt64(deficit));
        } else if (res == UpgradeResult::AlreadyMaxOrUnlocked) {
            TriggerPurchaseDeny(L"幻影剑伤害已达到终局满级 Lv.12");
        }
    } else if (g_selectedCategory == 2) {
        int64_t deficit = 0;
        int idx = std::max(0, std::min(kMirageSkillCount - 1, g_selectedSkill));
        if (TryUnlockMirageSkill(idx, &res, &deficit)) {
            std::wstring nameZh = Utf8ToWide(GetSkillDisplayNameZh(idx));
            TriggerPurchaseSuccess(L"已解锁幻影剑技：" + nameZh + L"！");
        } else if (res == UpgradeResult::InsufficientRedOrbs) {
            TriggerPurchaseDeny(L"红魔魂石不足，还差 " + FormatCommaInt64(deficit));
        } else if (res == UpgradeResult::AlreadyMaxOrUnlocked) {
            TriggerPurchaseDeny(L"该幻影剑技已解锁");
        }
    } else if (g_selectedCategory == 3) {
        int32_t deficit = 0;
        if (TryExpandDtGauge(&res, &deficit)) {
            // TryExpandDtGauge() already grants the +1.0 expanded rune in SyncDtCapToRuntime(newDtMax, true);
            // pass false here so we sync/clamp without double-granting a second rune!
            YamatoCombat::SyncDtCapFromProgression(false);
            ProgressionSnapshot s = GetProgressionSnapshot();
            wchar_t buf[128];
            std::swprintf(buf, 128, L"魔人槽扩容成功！当前上限 %d / 10 格（%ls DT）",
                          s.dtMaxRunes, FormatCommaInt64(static_cast<int64_t>(s.dtMaxRunes) * 1000).c_str());
            TriggerPurchaseSuccess(buf);
        } else if (res == UpgradeResult::InsufficientPurpleOrbs) {
            TriggerPurchaseDeny(L"紫魔魂石不足，还差 " + FormatCommaInt64(deficit) + L" 颗");
        } else if (res == UpgradeResult::AlreadyMaxOrUnlocked) {
            TriggerPurchaseDeny(L"魔人槽已扩容至满级 10 格");
        }
    } else if (g_selectedCategory == kCatOther) {
        int64_t deficit = 0;
        if (TryUnlockPortal(&res, &deficit)) {
            TriggerPurchaseSuccess(L"已解锁空间传送门：在地图上设置标记后，长按 X 开启传送门");
        } else if (res == UpgradeResult::InsufficientRedOrbs) {
            TriggerPurchaseDeny(L"红魔魂石不足，还差 " + FormatCommaInt64(deficit));
        } else if (res == UpgradeResult::AlreadyMaxOrUnlocked) {
            TriggerPurchaseDeny(L"空间传送门已解锁");
        }
    } else if (g_selectedCategory == kCatBlueHp) {
        // BalanceRevision=3: Blue Orb MaxHP expansion (Lv.0..10, +30 MaxHP per level)
        const UpgradeResult bres = TryExpandBlueHp();
        if (bres == UpgradeResult::Ok) {
            ProgressionSnapshot s = GetProgressionSnapshot();
            wchar_t buf[160];
            std::swprintf(buf, 160, L"扩容成功！生命上限 Lv.%d / %d（+%.0f MaxHP）",
                          s.blueHpLevel, kMaxBlueHpLevel,
                          static_cast<double>(s.currentBlueBonusHp));
            TriggerPurchaseSuccess(buf);
        } else if (bres == UpgradeResult::InsufficientBlueOrbs) {
            ProgressionSnapshot s = GetProgressionSnapshot();
            int64_t deficit = static_cast<int64_t>(s.nextBlueExpandCost) - static_cast<int64_t>(s.blueOrbs);
            TriggerPurchaseDeny(L"蓝魔魂石不足，还差 " + FormatCommaInt64(deficit > 0 ? deficit : 0) + L" 颗");
        } else if (bres == UpgradeResult::AlreadyMaxOrUnlocked) {
            TriggerPurchaseDeny(L"生命上限扩容已达到满级 Lv.10（+300 MaxHP）");
        } else {
            TriggerPurchaseDeny(L"当前无法扩容生命上限");
        }
    }
}

void ExecuteCurrentUndo() {
    using namespace YamatoProgression;
    DisarmResetAll();
    UpgradeResult res = UpgradeResult::InvalidArgument;

    if (g_selectedCategory == 0) {
        int64_t refunded = 0;
        if (TryRefundBodyDamage(&res, &refunded)) {
            ProgressionSnapshot s = GetProgressionSnapshot();
            wchar_t buf[160];
            std::swprintf(buf, 160, L"已撤销一阶！退还 %ls 红魔魂石，阎魔刀本体降至 Lv.%d（面板 %ls）",
                          FormatCommaInt64(refunded).c_str(), s.yamatoDamageLevel,
                          FormatCommaInt64(static_cast<int64_t>(std::llround(s.currentBodyDamage))).c_str());
            TriggerPurchaseSuccess(buf);
        } else {
            TriggerPurchaseDeny(L"阎魔刀本体已处于初始 Lv.1，无可撤销阶数");
        }
    } else if (g_selectedCategory == 1) {
        int64_t refunded = 0;
        if (TryRefundMirageDamage(&res, &refunded)) {
            ProgressionSnapshot s = GetProgressionSnapshot();
            wchar_t buf[160];
            std::swprintf(buf, 160, L"已撤销一阶！退还 %ls 红魔魂石，幻影剑降至 Lv.%d（基准 M=%ls）",
                          FormatCommaInt64(refunded).c_str(), s.mirageDamageLevel,
                          FormatCommaInt64(static_cast<int64_t>(std::llround(s.currentMirageDamage))).c_str());
            TriggerPurchaseSuccess(buf);
        } else {
            TriggerPurchaseDeny(L"幻影剑伤害已处于初始 Lv.1，无可撤销阶数");
        }
    } else if (g_selectedCategory == 2) {
        int64_t refunded = 0;
        int idx = std::max(0, std::min(kMirageSkillCount - 1, g_selectedSkill));
        if (TryRefundMirageSkill(idx, &res, &refunded)) {
            std::wstring nameZh = Utf8ToWide(GetSkillDisplayNameZh(idx));
            TriggerPurchaseSuccess(L"已撤销剑技「" + nameZh + L"」，退还 " + FormatCommaInt64(refunded) + L" 红魔魂石！");
        } else {
            TriggerPurchaseDeny(L"该幻影剑技尚未解锁，无需撤销");
        }
    } else if (g_selectedCategory == 3) {
        int32_t refunded = 0;
        if (TryRefundDtGauge(&res, &refunded)) {
            YamatoCombat::SyncDtCapFromProgression(false);
            ProgressionSnapshot s = GetProgressionSnapshot();
            wchar_t buf[160];
            std::swprintf(buf, 160, L"已撤销一格魔人槽！精确退还 %ls 颗紫魔魂石（当前上限 %d / 10 格）",
                          FormatCommaInt64(refunded).c_str(), s.dtMaxRunes);
            TriggerPurchaseSuccess(buf);
        } else {
            TriggerPurchaseDeny(L"魔人槽已处于初始 3 格，无可撤销格数");
        }
    } else if (g_selectedCategory == kCatOther) {
        int64_t refunded = 0;
        if (TryRefundPortal(&res, &refunded)) {
            TriggerPurchaseSuccess(L"已撤销空间传送门，退还 " + FormatCommaInt64(refunded) + L" 红魔魂石！");
        } else {
            TriggerPurchaseDeny(L"空间传送门尚未解锁，无需撤销");
        }
    } else if (g_selectedCategory == kCatBlueHp) {
        // BalanceRevision=3: single-step Blue Orb MaxHP refund (exact paid cost of the last tier)
        int32_t refunded = 0;
        const UpgradeResult bres = TryRefundBlueHp(&refunded);
        if (bres == UpgradeResult::Ok) {
            ProgressionSnapshot s = GetProgressionSnapshot();
            wchar_t buf[160];
            std::swprintf(buf, 160, L"已撤销一阶！精确退还 %ls 颗蓝魔魂石（生命上限 Lv.%d / %d）",
                          FormatCommaInt64(refunded).c_str(), s.blueHpLevel, kMaxBlueHpLevel);
            TriggerPurchaseSuccess(buf);
        } else {
            TriggerPurchaseDeny(L"生命上限扩容处于初始 Lv.0，无可撤销阶数");
        }
    }
}

void HandleResetAllTrigger() {
    using namespace YamatoProgression;
    ProgressionSnapshot prog = GetProgressionSnapshot();
    if (!prog.hasAnyUpgrade) {
        DisarmResetAll();
        TriggerPurchaseDeny(L"当前无任何已购升级，无需重置");
        return;
    }
    if (!g_resetAllArmed) {
        g_resetAllArmed    = true;
        g_resetAllArmTimer = 4.0f;
        YamatoCombat::PlayUiMoveSfx();
        wchar_t buf[224];
        std::swprintf(buf, 224, L"再次点击或按 R 确认重置全部升级（将精确退还 %ls 红魂 / %ls 紫魂 / %ls 蓝魂）",
                      FormatCommaInt64(prog.totalSpentRedOrbs).c_str(),
                      FormatCommaInt64(prog.totalSpentPurpleOrbs).c_str(),
                      FormatCommaInt64(prog.totalSpentBlueOrbs).c_str());
        SetFeedback(buf, false, false);
        g_feedbackTimerSec = 4.0f;
        return;
    }

    DisarmResetAll();
    int64_t redRef  = 0;
    int32_t purpRef = 0;
    int32_t blueRef = 0;
    // BalanceRevision=3 three-color signature: Red + Purple + Blue exact refunds
    const UpgradeResult res = TryResetAllUpgrades(&redRef, &purpRef, &blueRef);
    if (res == UpgradeResult::Ok) {
        YamatoCombat::SyncDtCapFromProgression(false);
        wchar_t buf[224];
        std::swprintf(buf, 224, L"已重置全部升级！精确退还 %ls 红魔魂石 / %ls 颗紫魔魂石 / %ls 颗蓝魔魂石",
                      FormatCommaInt64(redRef).c_str(),
                      FormatCommaInt64(purpRef).c_str(),
                      FormatCommaInt64(blueRef).c_str());
        TriggerPurchaseSuccess(buf);
    } else {
        TriggerPurchaseDeny(L"当前无任何已购升级，无需重置");
    }
}

enum class OrbKind : uint8_t { Red = 0, Purple = 1, Blue = 2 };

void DrawSmallOrbIcon(Ui2DRenderer& ui, const YfxTextureTable& tex, float x, float y, float sz, OrbKind kind, float alpha) {
    if (kind == OrbKind::Blue) {
        // No YFX1 blue-orb sprite exists yet: draw an ice-blue / indigo faceted crystal that matches
        // the red/purple sprite footprint and the UI's ice-cyan visual language.
        float cx = x + sz * 0.5f, cy = y + sz * 0.5f, r = sz * 0.46f;
        UiColor indigo = UiColor::FromHex(0x2E4BFF, alpha);
        UiColor ice    = UiColor::FromHex(0x4FA8FF, alpha);
        UiColor glint  = UiColor::FromHex(0xC4F4FF, alpha);
        ui.DrawTri(cx, cy - r, cx + r * 0.72f, cy, cx, cy + r, ice);
        ui.DrawTri(cx, cy - r, cx, cy + r, cx - r * 0.72f, cy, indigo);
        float r2 = r * 0.50f;
        ui.DrawTri(cx, cy - r2, cx + r2 * 0.72f, cy, cx, cy + r2, glint.MulAlpha(0.85f));
        ui.DrawTri(cx, cy - r2, cx, cy + r2, cx - r2 * 0.72f, cy, ice.MulAlpha(0.90f));
        return;
    }
    int slot = (kind == OrbKind::Purple) ? YFX_UI_PURPLE_ORB : YFX_UI_RED_ORB;
    ID3D11ShaderResourceView* srv = tex.Get(slot);
    if (srv) {
        ui.DrawSprite(srv, x, y, sz, sz, 0.0f, 0.0f, 1.0f, 1.0f,
                      UiColor{1.0f, 1.0f, 1.0f, alpha}, UiBlend::Premul, true);
    } else {
        float cx = x + sz * 0.5f, cy = y + sz * 0.5f, r = sz * 0.42f;
        UiColor c = (kind == OrbKind::Purple) ? UiColor::FromHex(0xB45EFF, alpha) : UiColor::FromHex(0xE83044, alpha);
        ui.DrawTri(cx, cy - r, cx + r * 0.75f, cy, cx, cy + r, c);
        ui.DrawTri(cx, cy - r, cx, cy + r, cx - r * 0.75f, cy, c.MulAlpha(0.85f));
    }
}

const wchar_t* GetBodyMilestoneText(int lv) {
    switch (lv) {
        case 1:  return L"幸存者 Lv.1 原版单手成品标杆";
        case 4:  return L"幸存者 Lv.10 原版主流单手标杆";
        case 7:  return L"幸存者 Lv.20 原版主流单手标杆";
        case 9:  return L"幸存者 Lv.25 (0传奇) 满配金太刀标杆 (2,699)";
        case 10: return L"0 传奇 Last Hope 标杆 (~3,900)";
        case 11: return L"满传奇 (250级) 满配金太刀标杆 (5,398)";
        case 12: return L"终局完全解放（超越满配共鸣村正 8,640）";
        default: return L"独立阶梯成长 · 面板与实战恒定一致";
    }
}

const wchar_t* GetSkillNameZhW(int idx) {
    switch (idx) {
        case 0: return L"环形幻剑阵";
        case 1: return L"急袭幻剑阵";
        case 2: return L"怒风幻剑阵";
        case 3: return L"暴雨幻剑阵";
        default: return L"幻影剑";
    }
}

const wchar_t* GetSkillNameEnW(int idx) {
    switch (idx) {
        case 0: return L"Spiral Blades";
        case 1: return L"Blistering Blades";
        case 2: return L"Storm Blades";
        case 3: return L"Heavy Rain Blades";
        default: return L"Mirage Blade";
    }
}

const wchar_t* GetSkillInputW(int idx) {
    switch (idx) {
        case 0: return L"长按 RMB  ·  消耗 1 DT";
        case 1: return L"Shift + W + RMB  ·  消耗 1 DT";
        case 2: return L"Shift + S + RMB  ·  消耗 1 DT";
        case 3: return L"Shift + S→W + RMB  ·  消耗 1 DT";
        default: return L"";
    }
}

const wchar_t* GetSkillSummaryW(int idx) {
    // BalanceRevision=3 per-hit / per-blade multipliers: 1.1x / 8.5x / 3.5x / 2.0x (kMirageSkillDmgMul)
    switch (idx) {
        case 0: return L"8把环绕护盾 · 最多24段 · 1.1x M/段（全中 26.4x M）";
        case 1: return L"8把左右对称齐射（无中轴挡准星）· 8.5x M/把（全中 68.0x M）";
        case 2: return L"6把环绕众剑齐发 + 强力击飞 · 3.5x M/把（全中 21.0x M）";
        case 3: return L"17把高空剑雨 + 2.8s 封在原地 · 2.0x M/把（单体 10 把 20.0x M）";
        default: return L"";
    }
}

const wchar_t* GetSkillDetailW(int idx) {
    // BalanceRevision=3: prices 2,500 / 7,500 / 18,000 / 32,000 (kSkillUnlockCost) & multipliers 1.1x / 8.5x / 3.5x / 2.0x
    switch (idx) {
        case 0: return L"在自身周围形成 8 把幻影剑作为护盾高速旋转 9 秒，每把最多命中 3 次（单段 1.1x M，满 24 段总计 26.4x M）。";
        case 1: return L"在身侧左右各 4 把对称形成众多幻影剑（无中轴挡准星），逐一高速射向敌人，单剑 8.5x M（8 把全中 68.0x M）。";
        case 2: return L"令 6 把幻影剑环绕锁定目标，蓄势后众剑齐发向心穿刺并强力击飞敌人，单剑 3.5x M（全中总倍率 21.0x M）。";
        case 3: return L"在目标上方制造 17 把致命剑雨，暂时将敌封在原地 2.8 秒，单剑 2.0x M，单体常规吃满 8~12 把（16.0~24.0x M）。";
        default: return L"";
    }
}

// Blue Orb preset display names (BalanceRevision=3 totals: 稳健 25 / 耐玩 42 / 硬核 76)
const wchar_t* GetBluePresetNameW(int preset) {
    switch (preset) {
        case 0:  return L"稳健档";
        case 1:  return L"耐玩档";
        case 2:  return L"硬核档";
        default: return L"未知档";
    }
}

// Purple Orb preset display names (BalanceRevision=3 totals: 稳健 18 / 耐玩 26 / 硬核 45)
const wchar_t* GetPurplePresetNameW(int preset) {
    switch (preset) {
        case 0:  return L"稳健档";
        case 1:  return L"耐玩档";
        case 2:  return L"硬核档";
        default: return L"未知档";
    }
}

// =========================================================================
// ESC Pause Menu Injected Entry ("[Y] 阎魔刀强化" / "[Y] YAMATO UPGRADE")
// =========================================================================
void RenderEscPauseEntry(Ui2DRenderer& ui,
                         const YfxTextureTable& tex,
                         const RenderFrameSnapshot& snap,
                         float W, float H,
                         float mx, float my,
                         bool hasLiveCursor,
                         bool lmbJustPressed,
                         bool yKeyJustPressed,
                         float dtSec) {
    const float s = H / 1080.0f;

    // Exact MenuInGame.xui 1280x720 virtual canvas alignment (verified on user screenshot + Data0.pak):
    // - Native menu items (继续 / 附加内容 / 选项 / 退出) start at x=177.5, y=110..335 (5-item) or y=110..380 (6-item).
    // - Left vertical "菜单" black banner spans y=112..512; bottom "[C] 进程选项" sits at y~590.
    // - Placing our entry at x=177, y=396 (55.0% Y, 594px @ 1080p) aligns pixel-flush with the native list,
    //   sits cleanly below both 5-item and 6-item lists with 0px overlap, and leaves ~200px above "[C] 进程选项"!
    const float xuiScale = H / 720.0f;
    const float xuiLeft  = std::max(0.0f, (W - H * (16.0f / 9.0f)) * 0.5f);
    const float btnX = std::round(xuiLeft + 177.0f * xuiScale);
    const float btnY = std::round(396.0f * xuiScale);
    const float btnW = std::round(284.0f * xuiScale);
    const float btnH = std::round(38.0f * xuiScale);

    const bool canOpen = (snap.hasYamatoOwned || g_cfg.upgradeUiAllowWithoutYamato) &&
                         YamatoProgression::HasActiveSaveSlot();
    g_escBtnCanOpen.store(canOpen, std::memory_order_release);

    if (!g_loggedEscProbeOnce) {
        g_loggedEscProbeOnce = true;
        EnsureEngineMenuExports();
        int32_t inGameId = -1, mainId = -1;
        uintptr_t gb = g_gameDllBase.load(std::memory_order_acquire);
        if (gb) {
            auto* pIn = reinterpret_cast<const int32_t*>(gb + RVA_GAME_SCREENID_MENU_INGAME);
            auto* pMn = reinterpret_cast<const int32_t*>(gb + RVA_GAME_SCREENID_MENU_MAIN);
            if (IsReadableMem(pIn, 4)) inGameId = *pIn;
            if (IsReadableMem(pMn, 4)) mainId   = *pMn;
        }
        LogMsg("EscMenuProbe: state=%d active=%d overlay=%d mode=%d menuInGameId=%d menuMainId=%d btnRect=(%.0f,%.0f,%.0f,%.0f) xuiCur=(%.0f,%.0f,ok=%d) acqFn=%d owned=%d",
               snap.menuState, snap.activeMenuScreenId, snap.overlayMenuScreenId, snap.menuMode,
               inGameId, mainId, btnX, btnY, btnW, btnH, mx, my, hasLiveCursor ? 1 : 0,
               g_fnAcquireInput ? 1 : 0, snap.hasYamatoOwned ? 1 : 0);
    }

    RectF r{btnX, btnY, btnW, btnH};
    EnterCriticalSection(&g_cs);
    g_escBtnRect = r;
    LeaveCriticalSection(&g_cs);
    g_escBtnVisible.store(true, std::memory_order_release);

    const bool hovered = hasLiveCursor && r.Contains(mx, my);

    const bool triggeredByMouse  = hovered && lmbJustPressed;
    const bool triggeredByHotkey = yKeyJustPressed;

    if (triggeredByMouse || triggeredByHotkey) {
        if (canOpen) {
            float seedX = hasLiveCursor ? mx : (W * 0.5f);
            float seedY = hasLiveCursor ? my : (H * 0.5f);
            EnterCriticalSection(&g_cs);
            g_mouseX = seedX;
            g_mouseY = seedY;
            g_inputQueue.clear();
            LeaveCriticalSection(&g_cs);
            g_mouseValid.store(true, std::memory_order_release);

            g_openFadeT = 0.0f;
            g_feedbackTimerSec = 0.0f;
            DisarmResetAll();
            g_escBtnVisible.store(false, std::memory_order_release);
            g_upgradeUiOpen.store(true, std::memory_order_release);
            g_state.upgradeUiOpen = true;

            HWND hwnd = g_hwnd.load(std::memory_order_acquire);
            if (hwnd) PostMessageW(hwnd, WM_YAMATO_MENU_SYNC, 0, 0);
            YamatoCombat::PlayUiConfirmSfx();
            return;
        } else {
            g_shrineHintTimer = 4.2f;
            YamatoCombat::PlayUiDenySfx();
        }
    }

    float pulse = 0.5f + 0.5f * std::sin(g_animClockSec * 3.8f);
    UiColor fillTop, fillBot, borderCol, accentCol, textCol;
    if (!canOpen) {
        fillTop   = UiColor::FromHex(0x0B101A, hovered ? 0.86f : 0.72f);
        fillBot   = UiColor::FromHex(0x070B12, hovered ? 0.88f : 0.76f);
        borderCol = UiColor::FromHex(0x4E6078, hovered ? 0.75f : 0.45f);
        accentCol = UiColor::FromHex(0x5E7899, 0.55f);
        textCol   = UiColor::FromHex(0x8A9BB2, 0.88f);
    } else if (hovered) {
        fillTop   = UiColor::FromHex(0x163052, 0.96f);
        fillBot   = UiColor::FromHex(0x0C1D36, 0.96f);
        borderCol = UiColor::FromHex(0x78ECFF, 0.98f);
        accentCol = UiColor::FromHex(0xAEF6FF, 1.00f);
        textCol   = UiColor::FromHex(0xFFFFFF, 1.00f);
    } else {
        fillTop   = UiColor::FromHex(0x0B1424, 0.88f);
        fillBot   = UiColor::FromHex(0x070D19, 0.90f);
        borderCol = UiColor::FromHex(0x3E8AC2, 0.70f + 0.14f * pulse);
        accentCol = UiColor::FromHex(0x4CCBFF, 0.80f + 0.18f * pulse);
        textCol   = UiColor::FromHex(0xE0F0FF, 0.97f);
    }

    ui.DrawAngularPanel(btnX, btnY, btnW, btnH, 9.0f * s, fillTop, fillBot, borderCol, accentCol);
    // Vergil ice-cyan vertical energy bar on left edge
    ui.DrawRect(btnX + 3.0f * s, btnY + 9.0f * s, 3.5f * s, btnH - 18.0f * s, accentCol);

    // Native-style "[Y]" keycap badge (matching DL1's "[C] 进程选项" / "[F] 登录 EPIC" visual language)
    float keySz = 28.0f * s;
    float keyX  = btnX + 13.0f * s;
    float keyY  = btnY + (btnH - keySz) * 0.5f;
    UiColor keyBg = hovered && canOpen
        ? UiColor::FromHex(0x244B78, 0.96f)
        : UiColor::FromHex(0x141E30, 0.92f);
    UiColor keyBd = hovered && canOpen
        ? UiColor::FromHex(0x96F2FF, 0.98f)
        : UiColor::FromHex(0x6C9BC4, 0.78f);
    ui.DrawRect(keyX, keyY, keySz, keySz, keyBg);
    ui.DrawRectOutline(keyX, keyY, keySz, keySz, 1.3f * s, keyBd);
    ui.DrawTextCenterShadowW(keyX + keySz * 0.5f, keyY + (keySz - 17.0f * s) * 0.44f,
                             17.0f * s, L"Y",
                             canOpen ? UiColor::FromHex(0xEAF8FF, 1.0f) : UiColor::FromHex(0x8A9CB2, 0.85f),
                             true, false);

    float textX = keyX + keySz + 11.0f * s;
    if (hovered && canOpen) {
        ui.DrawSelectionArrow(textX, btnY + btnH * 0.5f - 6.0f * s, 12.0f * s,
                              UiColor::FromHex(0x74ECFF, 1.0f));
        textX += 14.0f * s;
    }

    const wchar_t* label = ShouldUseChineseUi() ? L"阎魔刀强化" : L"YAMATO UPGRADE";
    float textPx = (ShouldUseChineseUi() ? 21.5f : 18.5f) * s;
    ui.DrawTextShadowW(textX, btnY + (btnH - textPx) * 0.45f, textPx, label, textCol, true, false);

    // Compact Red Orb balance preview on right side of button
    auto prog = YamatoProgression::GetProgressionSnapshot();
    if (canOpen) {
        std::wstring orbTxt = FormatCommaInt64(prog.redOrbs);
        float numPx = 17.0f * s;
        float iconSz = 22.0f * s;
        float numW = ui.MeasureTextW(orbTxt.c_str(), numPx, true, true);
        float rightEdge = btnX + btnW - 16.0f * s;
        ui.DrawTextShadowW(rightEdge - numW, btnY + (btnH - numPx) * 0.48f, numPx,
                           orbTxt.c_str(), UiColor::FromHex(0xFFD6DC, 0.92f), true, true);
        DrawSmallOrbIcon(ui, tex, rightEdge - numW - iconSz - 6.0f * s, btnY + (btnH - iconSz) * 0.5f, iconSz, OrbKind::Red, 0.95f);
    } else {
        const wchar_t* lockTag = ShouldUseChineseUi() ? L"未获取" : L"LOCKED";
        ui.DrawTextRightShadowW(btnX + btnW - 16.0f * s, btnY + (btnH - 15.0f * s) * 0.5f,
                                15.0f * s, lockTag, UiColor::FromHex(0x7E90A8, 0.85f), false, false);
    }

    // Tower Rooftop plastic chair shrine hint when Yamato not yet picked up
    if (g_shrineHintTimer > 0.0f) {
        g_shrineHintTimer = std::max(0.0f, g_shrineHintTimer - dtSec);
    }
    if (!canOpen && (hovered || g_shrineHintTimer > 0.0f)) {
        float ha = (g_shrineHintTimer > 0.0f) ? std::min(1.0f, g_shrineHintTimer * 2.0f) : 0.92f;
        const wchar_t* hint = ShouldUseChineseUi()
            ? L"请先前往塔楼楼顶白色塑料椅圣坛拾取阎魔刀"
            : L"Claim Yamato at the Tower Rooftop white plastic chair shrine first";
        float hintPx = 15.5f * s;
        float hw = ui.MeasureTextW(hint, hintPx, false, false) + 26.0f * s;
        float hh = 32.0f * s;
        float hx = btnX;
        float hy = btnY + btnH + 8.0f * s;
        ui.DrawAngularPanel(hx, hy, hw, hh, 6.0f * s,
                            UiColor::FromHex(0x141A28, 0.92f * ha),
                            UiColor::FromHex(0x0B101A, 0.94f * ha),
                            UiColor::FromHex(0x7FA8D4, 0.65f * ha),
                            UiColor::FromHex(0x52C8FF, 0.75f * ha));
        ui.DrawTextShadowW(hx + 13.0f * s, hy + (hh - hintPx) * 0.46f, hintPx,
                           hint, UiColor::FromHex(0xC8DDF4, ha), false, false);
    }
}

// =========================================================================
// Full-Screen DMC5 Nico / Divinity-Statue Style Upgrade UI
// =========================================================================
void RenderFullUpgradeScreen(Ui2DRenderer& ui,
                             const YfxTextureTable& tex,
                             const RenderFrameSnapshot& snap,
                             float W, float H,
                             float mx, float my,
                             const std::vector<InputEvt>& evts,
                             float dtSec) {
    using namespace YamatoProgression;

    g_openFadeT        = std::min(1.0f, g_openFadeT + dtSec * 6.5f);
    g_purchasePulseT   = std::max(0.0f, g_purchasePulseT - dtSec * 2.1f);
    g_denyPulseT       = std::max(0.0f, g_denyPulseT - dtSec * 3.0f);
    g_orbCounterPulseT = std::max(0.0f, g_orbCounterPulseT - dtSec * 2.6f);
    if (g_feedbackTimerSec > 0.0f) {
        g_feedbackTimerSec = std::max(0.0f, g_feedbackTimerSec - dtSec);
        if (g_feedbackTimerSec <= 0.0f) g_feedbackMsg.clear();
    }
    if (g_resetAllArmed) {
        g_resetAllArmTimer = std::max(0.0f, g_resetAllArmTimer - dtSec);
        if (g_resetAllArmTimer <= 0.0f) {
            DisarmResetAll();
        }
    }

    const float a = g_openFadeT;
    const float s = std::min(W / 1920.0f, H / 1080.0f);
    const float sc = std::max(0.62f, s);

    // 1. Dark indigo full-screen backdrop rgba(8, 12, 20, 0.88) + Vergil atmospheric glow lines
    ui.DrawRectGradientV(0.0f, 0.0f, W, H,
                         UiColor{8.0f / 255.0f, 12.0f / 255.0f, 20.0f / 255.0f, 0.90f * a},
                         UiColor{6.0f / 255.0f, 10.0f / 255.0f, 18.0f / 255.0f, 0.88f * a});
    // Subtle decorative Vergil diagonal accent beams
    ui.DrawLine(0.0f, H * 0.14f, W * 0.24f, 0.0f, 1.5f * sc, UiColor::FromHex(0x36A8E8, 0.22f * a));
    ui.DrawLine(W * 0.78f, H, W, H * 0.82f, 1.5f * sc, UiColor::FromHex(0x7C48E8, 0.22f * a));

    // Main centered panel geometry
    const float winW = std::min(W * 0.92f, 1460.0f * sc);
    const float winH = std::min(H * 0.89f, 860.0f * sc);
    const float winX = std::round((W - winW) * 0.5f);
    const float winY = std::round((H - winH) * 0.5f);

    const float topH  = std::round(112.0f * sc);
    const float pad   = std::round(18.0f * sc);
    const float sideW = std::round(winW * 0.255f);
    const float bodyY = winY + topH + std::round(12.0f * sc);
    const float bodyH = winH - topH - std::round(12.0f * sc);
    const float rightX = winX + sideW + std::round(14.0f * sc);
    const float rightW = winW - sideW - std::round(14.0f * sc);

    // Compute interactive button rectangles upfront so queued clicks process cleanly before rendering!
    RectF rCloseBtn{winX + winW - pad - 126.0f * sc, winY + 14.0f * sc, 126.0f * sc, 36.0f * sc};

    const float resetBtnH = std::round(56.0f * sc);
    const float catGap    = std::round(10.0f * sc);
    RectF rResetAllBtn{
        winX + pad,
        bodyY + bodyH - pad - resetBtnH,
        sideW - pad * 2.0f,
        resetBtnH
    };
    // 5 category cards share the column between the body top padding and the Reset All button.
    // availCatH already excludes the catGap that separates the last card from the Reset button;
    // the card height is floored so rounding can never push the stack past the panel bottom.
    RectF rCatBtns[kCategoryCount]{};
    {
        float cy         = bodyY + pad;
        float availCatH  = (rResetAllBtn.y - catGap) - cy;
        float catPitch   = (availCatH + catGap) / static_cast<float>(kCategoryCount);
        float ch         = std::floor(catPitch - catGap);
        for (int i = 0; i < kCategoryCount; ++i) {
            rCatBtns[i] = {winX + pad, std::round(cy + i * catPitch), sideW - pad * 2.0f, ch};
        }
    }

    const float upperH = std::round(bodyH * 0.56f);
    const float detailY = bodyY + upperH + std::round(12.0f * sc);
    const float detailH = bodyH - upperH - std::round(12.0f * sc);

    RectF rSkillCards[4]{};
    {
        float sy = bodyY + pad + 26.0f * sc;
        float availH = upperH - pad * 2.0f - 26.0f * sc;
        float sgap = 8.0f * sc;
        float sh = (availH - sgap * 3.0f) / 4.0f;
        for (int i = 0; i < 4; ++i) {
            rSkillCards[i] = {rightX + pad, sy + i * (sh + sgap), rightW - pad * 2.0f, sh};
        }
    }

    RectF rConfirmBtn{
        rightX + rightW - pad - 274.0f * sc,
        detailY + detailH - pad - 46.0f * sc,
        274.0f * sc,
        46.0f * sc
    };
    RectF rUndoBtn{
        rConfirmBtn.x - 12.0f * sc - 262.0f * sc,
        rConfirmBtn.y,
        262.0f * sc,
        46.0f * sc
    };

    // Blue Orb MaxHP (category 6) upper-panel layout metrics — shared by click hit-testing and drawing
    constexpr float kBlueCardH   = 118.0f;
    constexpr float kBlueLadderH = 78.0f;
    constexpr float kBlueChipH   = 44.0f;
    RectF rBluePresetBtns[kBluePresetCount]{};
    {
        const float bRx = rightX + pad;
        const float bRw = rightW - pad * 2.0f;
        const float bCardY      = bodyY + pad + 26.0f * sc;
        const float bLadderHdrY = bCardY + kBlueCardH * sc + 16.0f * sc;
        const float bLadderY    = bLadderHdrY + 26.0f * sc;
        const float bChipHdrY   = bLadderY + kBlueLadderH * sc + 16.0f * sc;
        const float bChipY      = bChipHdrY + 26.0f * sc;
        const float chipGap     = 10.0f * sc;
        const float chipW       = (bRw - chipGap * static_cast<float>(kBluePresetCount - 1))
                                / static_cast<float>(kBluePresetCount);
        for (int i = 0; i < kBluePresetCount; ++i) {
            rBluePresetBtns[i] = {bRx + static_cast<float>(i) * (chipW + chipGap), bChipY, chipW, kBlueChipH * sc};
        }
    }

    // 2. Process queued keyboard / wheel / click events
    bool closeRequested = false;
    bool closeViaClick  = false;
    for (const auto& ev : evts) {
        if (ev.kind == InputEvtKind::KeyDown) {
            uint32_t k = ev.vk;
            if (k == 'R') {
                HandleResetAllTrigger();
                continue;
            }
            DisarmResetAll();
            if (k >= '1' && k < '1' + kCategoryCount) {
                int target = static_cast<int>(k - '1');
                if (g_selectedCategory != target) {
                    g_selectedCategory = target;
                    g_focusColumn = (target == 2) ? 1 : 0;
                    YamatoCombat::PlayUiMoveSfx();
                }
            } else if (k == VK_UP || k == 'W') {
                if (g_selectedCategory == 2 && g_focusColumn == 1) {
                    g_selectedSkill = (g_selectedSkill + 3) % 4;
                } else {
                    g_selectedCategory = (g_selectedCategory + kCategoryCount - 1) % kCategoryCount;
                }
                YamatoCombat::PlayUiMoveSfx();
            } else if (k == VK_DOWN || k == 'S') {
                if (g_selectedCategory == 2 && g_focusColumn == 1) {
                    g_selectedSkill = (g_selectedSkill + 1) % 4;
                } else {
                    g_selectedCategory = (g_selectedCategory + 1) % kCategoryCount;
                }
                YamatoCombat::PlayUiMoveSfx();
            } else if (k == VK_LEFT || k == 'A') {
                if (g_focusColumn != 0) {
                    g_focusColumn = 0;
                    YamatoCombat::PlayUiMoveSfx();
                }
            } else if (k == VK_RIGHT || k == 'D') {
                if (g_focusColumn != 1) {
                    g_focusColumn = 1;
                    YamatoCombat::PlayUiMoveSfx();
                }
            } else if (k == VK_RETURN || k == VK_SPACE) {
                ExecuteCurrentAction();
            } else if (k == VK_BACK) {
                ExecuteCurrentUndo();
            }
        } else if (ev.kind == InputEvtKind::Wheel) {
            DisarmResetAll();
            int dir = (ev.delta > 0) ? -1 : 1;
            if (g_selectedCategory == 2) {
                g_selectedSkill = (g_selectedSkill + dir + 4) % 4;
            } else {
                g_selectedCategory = (g_selectedCategory + dir + kCategoryCount) % kCategoryCount;
            }
            YamatoCombat::PlayUiMoveSfx();
        } else if (ev.kind == InputEvtKind::LeftClick) {
            if (rResetAllBtn.Contains(ev.mx, ev.my)) {
                HandleResetAllTrigger();
                continue;
            }
            DisarmResetAll();
            if (rCloseBtn.Contains(ev.mx, ev.my)) {
                closeRequested = true;
                closeViaClick  = true;
                break;
            }
            bool handled = false;
            if (!handled) {
                for (int i = 0; i < kCategoryCount; ++i) {
                    if (rCatBtns[i].Contains(ev.mx, ev.my)) {
                        if (g_selectedCategory != i) {
                            g_selectedCategory = i;
                            g_focusColumn = (i == 2) ? 1 : 0;
                            YamatoCombat::PlayUiMoveSfx();
                        }
                        handled = true;
                        break;
                    }
                }
            }
            if (!handled && g_selectedCategory == 2) {
                for (int i = 0; i < 4; ++i) {
                    if (rSkillCards[i].Contains(ev.mx, ev.my)) {
                        g_focusColumn = 1;
                        if (g_selectedSkill != i) {
                            g_selectedSkill = i;
                            YamatoCombat::PlayUiMoveSfx();
                        }
                        handled = true;
                        break;
                    }
                }
            }
            if (!handled && g_selectedCategory == kCatBlueHp) {
                // BlueOrbPreset switch item (BalanceRevision=3): only affects FUTURE tiers
                for (int i = 0; i < kBluePresetCount; ++i) {
                    if (rBluePresetBtns[i].Contains(ev.mx, ev.my)) {
                        ProgressionSnapshot ps = GetProgressionSnapshot();
                        if (ps.blueOrbPreset != i) {
                            SetBlueOrbPreset(i);
                            wchar_t pbuf[160];
                            std::swprintf(pbuf, 160, L"蓝魔魂石档位已切换为：%ls（满 10 阶共 %d 颗）· 仅影响未解锁阶梯",
                                          GetBluePresetNameW(i), GetBluePresetTotalCost(i));
                            SetFeedback(pbuf, false, false);
                            g_feedbackTimerSec = 3.4f;
                            YamatoCombat::PlayUiMoveSfx();
                        }
                        handled = true;
                        break;
                    }
                }
            }
            if (!handled && rUndoBtn.Contains(ev.mx, ev.my)) {
                ExecuteCurrentUndo();
                handled = true;
            }
            if (!handled && rConfirmBtn.Contains(ev.mx, ev.my)) {
                ExecuteCurrentAction();
                handled = true;
            }
        }
    }

    if (closeRequested) {
        DisarmResetAll();
        // Set swallowNextLBtnUp BEFORE clearing g_upgradeUiOpen so an already-queued WM_LBUTTONUP never leaks
        if (closeViaClick) {
            g_swallowNextLBtnUp.store(true, std::memory_order_release);
        }
        g_upgradeUiOpen.store(false, std::memory_order_release);
        g_state.upgradeUiOpen = false;
        HWND hwnd = g_hwnd.load(std::memory_order_acquire);
        if (hwnd) PostMessageW(hwnd, WM_YAMATO_MENU_SYNC, 0, 0);
        YamatoCombat::PlayUiMoveSfx();
        return;
    }

    // Fetch live progression snapshot AFTER any clicks/upgrades executed above
    const ProgressionSnapshot prog = GetProgressionSnapshot();
    const int survLv = std::max(1, std::min(kMaxSurvivorLevel, snap.survivorLevel));
    const double survMul = (snap.survivorOrbMul > 0.5f)
        ? static_cast<double>(snap.survivorOrbMul)
        : GetSurvivorOrbMultiplier(survLv);

    // =====================================================================
    // 3. TOP BAR: Title, Survivor Multiplier, Live Orbs, [ESC 返回]
    // =====================================================================
    ui.DrawAngularPanel(winX, winY, winW, topH, 14.0f * sc,
                        UiColor::FromHex(0x0E182A, 0.94f * a),
                        UiColor::FromHex(0x09101D, 0.96f * a),
                        UiColor::FromHex(0x4698CC, 0.72f * a),
                        UiColor::FromHex(0x5CE0FF, 0.95f * a));

    // Title: YAMATO / 阎魔刀强化
    float titleY = winY + 14.0f * sc;
    float titlePx = 32.0f * sc;
    float xTitle = winX + pad + 6.0f * sc;
    ui.DrawTextShadowW(xTitle, titleY, titlePx, L"YAMATO", UiColor::FromHex(0x52DCFF, a), true, false);
    xTitle += ui.MeasureTextW(L"YAMATO", titlePx, true, false);
    ui.DrawTextShadowW(xTitle, titleY, titlePx, L"  /  ", UiColor::FromHex(0x6D8AA8, a), false, false);
    xTitle += ui.MeasureTextW(L"  /  ", titlePx, false, false);
    ui.DrawTextShadowW(xTitle, titleY, titlePx, L"阎魔刀强化", UiColor::FromHex(0xF2F8FF, a), true, false);

    // Subtitle: Survivor Level & Red Orb Multiplier
    wchar_t survBuf[128];
    std::swprintf(survBuf, 128, L"幸存者 Lv.%d  (红魂倍率 %.2fx)", survLv, survMul);
    ui.DrawTextShadowW(winX + pad + 8.0f * sc, winY + 64.0f * sc, 19.0f * sc,
                       survBuf, UiColor::FromHex(0x9CC2E4, a), false, true);

    // Top-right [ESC 返回] button
    bool closeHov = rCloseBtn.Contains(mx, my);
    ui.DrawAngularPanel(rCloseBtn.x, rCloseBtn.y, rCloseBtn.w, rCloseBtn.h, 7.0f * sc,
                        closeHov ? UiColor::FromHex(0x1E3858, 0.95f * a) : UiColor::FromHex(0x101C30, 0.92f * a),
                        closeHov ? UiColor::FromHex(0x13263E, 0.95f * a) : UiColor::FromHex(0x0A1220, 0.94f * a),
                        closeHov ? UiColor::FromHex(0x7AE8FF, 0.98f * a) : UiColor::FromHex(0x4E7299, 0.72f * a),
                        closeHov ? UiColor::FromHex(0x88EEFF, 1.00f * a) : UiColor{0, 0, 0, 0});
    ui.DrawTextCenterShadowW(rCloseBtn.x + rCloseBtn.w * 0.5f, rCloseBtn.y + (rCloseBtn.h - 17.0f * sc) * 0.46f,
                             17.0f * sc, L"[ESC 返回]",
                             closeHov ? UiColor::FromHex(0xFFFFFF, a) : UiColor::FromHex(0xC6DCF2, a), true, false);

    // Live Blue Orb + Purple Orb + Red Orb balances (left of [ESC 返回])
    {
        float orbNumPx = 24.0f * sc;
        float orbIconSz = 30.0f * sc;
        float rowCenterY = rCloseBtn.y + rCloseBtn.h * 0.5f;
        float rightCursor = rCloseBtn.x - 26.0f * sc;

        // Blue Orbs (BalanceRevision=3) — ice-blue / indigo crystal pill, same pill metrics as Red/Purple
        std::wstring blueStr = FormatCommaInt64(prog.blueOrbs);
        float blueW = ui.MeasureTextW(blueStr.c_str(), orbNumPx, true, true);
        float bluePillW = orbIconSz + 10.0f * sc + blueW + 26.0f * sc;
        float bluePillX = rightCursor - bluePillW;
        ui.DrawRect(bluePillX, rowCenterY - 19.0f * sc, bluePillW, 38.0f * sc, UiColor::FromHex(0x0A1430, 0.85f * a));
        ui.DrawRectOutline(bluePillX, rowCenterY - 19.0f * sc, bluePillW, 38.0f * sc, 1.2f * sc,
                           UiColor::FromHex(0x5AA8FF, (0.62f + 0.35f * g_orbCounterPulseT) * a));
        DrawSmallOrbIcon(ui, tex, bluePillX + 10.0f * sc, rowCenterY - orbIconSz * 0.5f, orbIconSz, OrbKind::Blue, a);
        ui.DrawTextShadowW(bluePillX + 10.0f * sc + orbIconSz + 8.0f * sc, rowCenterY - orbNumPx * 0.52f,
                           orbNumPx, blueStr.c_str(), UiColor::FromHex(0xD6ECFF, a), true, true);

        // Purple Orbs
        rightCursor = bluePillX - 16.0f * sc;
        std::wstring purpStr = FormatCommaInt64(prog.purpleOrbs);
        float purpW = ui.MeasureTextW(purpStr.c_str(), orbNumPx, true, true);
        float purpPillW = orbIconSz + 10.0f * sc + purpW + 24.0f * sc;
        float purpPillX = rightCursor - purpPillW;
        ui.DrawRect(purpPillX, rowCenterY - 19.0f * sc, purpPillW, 38.0f * sc, UiColor::FromHex(0x160D28, 0.85f * a));
        ui.DrawRectOutline(purpPillX, rowCenterY - 19.0f * sc, purpPillW, 38.0f * sc, 1.2f * sc,
                           UiColor::FromHex(0xA45BFF, (0.62f + 0.35f * g_orbCounterPulseT) * a));
        DrawSmallOrbIcon(ui, tex, purpPillX + 10.0f * sc, rowCenterY - orbIconSz * 0.5f, orbIconSz, OrbKind::Purple, a);
        ui.DrawTextShadowW(purpPillX + 10.0f * sc + orbIconSz + 8.0f * sc, rowCenterY - orbNumPx * 0.52f,
                           orbNumPx, purpStr.c_str(), UiColor::FromHex(0xEED8FF, a), true, true);

        // Red Orbs
        rightCursor = purpPillX - 16.0f * sc;
        std::wstring redStr = FormatCommaInt64(prog.redOrbs);
        float redW = ui.MeasureTextW(redStr.c_str(), orbNumPx, true, true);
        float redPillW = orbIconSz + 10.0f * sc + redW + 28.0f * sc;
        float redPillX = rightCursor - redPillW;
        ui.DrawRect(redPillX, rowCenterY - 19.0f * sc, redPillW, 38.0f * sc, UiColor::FromHex(0x240C14, 0.85f * a));
        ui.DrawRectOutline(redPillX, rowCenterY - 19.0f * sc, redPillW, 38.0f * sc, 1.2f * sc,
                           UiColor::FromHex(0xE8384C, (0.65f + 0.35f * g_orbCounterPulseT) * a));
        DrawSmallOrbIcon(ui, tex, redPillX + 10.0f * sc, rowCenterY - orbIconSz * 0.5f, orbIconSz, OrbKind::Red, a);
        ui.DrawTextShadowW(redPillX + 10.0f * sc + orbIconSz + 8.0f * sc, rowCenterY - orbNumPx * 0.52f,
                           orbNumPx, redStr.c_str(), UiColor::FromHex(0xFFE6EA, a), true, true);
    }

    // =====================================================================
    // 4. LEFT SIDEBAR: 5 Categories (Body / Mirage Damage / Mirage Skills / DT / Other)
    // =====================================================================
    ui.DrawAngularPanel(winX, bodyY, sideW, bodyH, 12.0f * sc,
                        UiColor::FromHex(0x0B1322, 0.92f * a),
                        UiColor::FromHex(0x070C17, 0.94f * a),
                        UiColor::FromHex(0x366494, 0.62f * a),
                        UiColor::FromHex(0x4CC8FF, 0.72f * a));

    static const wchar_t* kCatTitles[kCategoryCount] = {
        L"[1] 阎魔刀本体",
        L"[2] 幻影剑伤害",
        L"[3] 幻影剑技",
        L"[4] 魔人槽 (DT)",
        L"[5] 其他",
        L"[6] 蓝魂生命上限"
    };
    wchar_t catSubs[kCategoryCount][64];
    std::swprintf(catSubs[0], 64, L"Lv.%d / 12   ·  面板 %ls",
                  prog.yamatoDamageLevel, FormatCommaInt64(static_cast<int64_t>(std::llround(prog.currentBodyDamage))).c_str());
    std::swprintf(catSubs[1], 64, L"Lv.%d / 12   ·  M = %ls",
                  prog.mirageDamageLevel, FormatCommaInt64(static_cast<int64_t>(std::llround(prog.currentMirageDamage))).c_str());
    std::swprintf(catSubs[2], 64, L"%d / 4 已解锁", prog.unlockedSkillCount);
    std::swprintf(catSubs[3], 64, L"%d / %d 格", prog.dtMaxRunes, kMaxDtRunes);
    std::swprintf(catSubs[kCatOther], 64, L"%d / 1 已解锁", prog.portalUnlocked ? 1 : 0);
    std::swprintf(catSubs[kCatBlueHp], 64, L"Lv.%d / %d   ·  +%ls MaxHP",
                  prog.blueHpLevel, kMaxBlueHpLevel,
                  FormatCommaInt64(static_cast<int64_t>(std::llround(prog.currentBlueBonusHp))).c_str());

    for (int i = 0; i < kCategoryCount; ++i) {
        const RectF& rc = rCatBtns[i];
        bool sel = (g_selectedCategory == i);
        bool hov = rc.Contains(mx, my);
        bool isDtCat    = (i == 3);
        bool isOtherCat = (i == kCatOther);
        bool isBlueCat  = (i == kCatBlueHp);

        // DT keeps its purple accent; the "Other" category uses a warm gold accent;
        // the Blue Orb MaxHP category uses an indigo / ice-blue accent.
        UiColor accent = isDtCat    ? UiColor::FromHex(0xB86BFF, a)
                      : isOtherCat ? UiColor::FromHex(0xFFC866, a)
                      : isBlueCat  ? UiColor::FromHex(0x6E9CFF, a)
                                   : UiColor::FromHex(0x4EE0FF, a);
        UiColor fTop = sel ? (isDtCat    ? UiColor::FromHex(0x261646, 0.96f * a)
                             : isOtherCat ? UiColor::FromHex(0x3A2A12, 0.96f * a)
                             : isBlueCat  ? UiColor::FromHex(0x14224E, 0.96f * a)
                                          : UiColor::FromHex(0x142A48, 0.96f * a))
                     : hov ? UiColor::FromHex(0x111E33, 0.92f * a)
                           : UiColor::FromHex(0x0B1322, 0.84f * a);
        UiColor fBot = sel ? (isDtCat ? UiColor::FromHex(0x180E30, 0.96f * a) : UiColor::FromHex(0x0D1D34, 0.96f * a))
                           : UiColor::FromHex(0x080E1A, 0.86f * a);
        UiColor bd   = sel ? accent.MulAlpha(0.95f)
                     : hov ? UiColor::FromHex(0x5284B4, 0.78f * a)
                           : UiColor::FromHex(0x283C58, 0.55f * a);

        ui.DrawAngularPanel(rc.x, rc.y, rc.w, rc.h, 8.0f * sc, fTop, fBot, bd,
                            sel ? accent : UiColor{0, 0, 0, 0});

        if (sel) {
            ui.DrawRect(rc.x + 2.0f * sc, rc.y + 10.0f * sc, 4.0f * sc, rc.h - 20.0f * sc, accent);
            ui.DrawSelectionArrow(rc.x + 14.0f * sc, rc.y + 22.0f * sc, 13.0f * sc, accent);
        }

        float tx = rc.x + (sel ? 34.0f : 18.0f) * sc;
        ui.DrawTextShadowW(tx, rc.y + 17.0f * sc, 22.0f * sc, kCatTitles[i],
                           sel ? UiColor::FromHex(0xFFFFFF, a) : UiColor::FromHex(0xC0D4E8, a), true, false);
        ui.DrawTextShadowW(rc.x + 18.0f * sc, rc.y + 52.0f * sc, 16.5f * sc, catSubs[i],
                           sel ? UiColor::FromHex(0xA6DCFF, a) : UiColor::FromHex(0x7B94B2, a), false, true);

        // Mini visual progress ticks at bottom of each category card
        float barX = rc.x + 18.0f * sc;
        float barY = rc.y + rc.h - 22.0f * sc;
        float barW = rc.w - 36.0f * sc;
        int totalTicks = (i == 0 || i == 1) ? 12
                       : (i == 2) ? 4
                       : (i == 3) ? 10
                       : (i == kCatBlueHp) ? kMaxBlueHpLevel
                                           : 1;
        int filledTicks = (i == 0) ? prog.yamatoDamageLevel
                        : (i == 1) ? prog.mirageDamageLevel
                        : (i == 2) ? prog.unlockedSkillCount
                        : (i == 3) ? prog.dtMaxRunes
                        : (i == kCatBlueHp) ? prog.blueHpLevel
                                   : (prog.portalUnlocked ? 1 : 0);
        float tgap = 3.0f * sc;
        float tw = (barW - tgap * static_cast<float>(totalTicks - 1)) / static_cast<float>(totalTicks);
        for (int t = 0; t < totalTicks; ++t) {
            bool lit = (t < filledTicks);
            UiColor tc = lit ? (isDtCat   ? UiColor::FromHex(0xB466FF, 0.92f * a)
                              : isBlueCat ? UiColor::FromHex(0x6E9CFF, 0.92f * a)
                                          : UiColor::FromHex(0x46D4FF, 0.92f * a))
                             : UiColor::FromHex(0x1E2A3E, 0.80f * a);
            ui.DrawRect(barX + t * (tw + tgap), barY, tw, 6.0f * sc, tc);
        }
    }

    // Global Reset All Upgrades button at bottom of Left Sidebar (two-step confirmation anti-misclick)
    {
        bool hasAny = prog.hasAnyUpgrade;
        bool hov    = rResetAllBtn.Contains(mx, my);
        bool armed  = g_resetAllArmed && hasAny;
        float pulse = 0.5f + 0.5f * std::sin(g_animClockSec * 8.0f);

        UiColor rTop, rBot, rBd, rAcc, rTxt;
        if (!hasAny) {
            rTop = UiColor::FromHex(0x0B101B, 0.78f * a);
            rBot = UiColor::FromHex(0x070B13, 0.82f * a);
            rBd  = UiColor::FromHex(0x28364A, 0.50f * a);
            rAcc = UiColor{0, 0, 0, 0};
            rTxt = UiColor::FromHex(0x5E7088, 0.85f * a);
        } else if (armed) {
            rTop = UiColor::FromHex(0x5A1C1E, (0.94f + 0.05f * pulse) * a);
            rBot = UiColor::FromHex(0x360E12, 0.96f * a);
            rBd  = UiColor::FromHex(0xFFB454, (0.86f + 0.14f * pulse) * a);
            rAcc = UiColor::FromHex(0xFF6B5C, a);
            rTxt = UiColor::FromHex(0xFFF2D6, a);
        } else {
            rTop = hov ? UiColor::FromHex(0x2E1624, 0.95f * a) : UiColor::FromHex(0x191222, 0.90f * a);
            rBot = hov ? UiColor::FromHex(0x1E0D18, 0.96f * a) : UiColor::FromHex(0x100B18, 0.92f * a);
            rBd  = hov ? UiColor::FromHex(0xFF7B8E, 0.92f * a) : UiColor::FromHex(0x884256, 0.72f * a);
            rAcc = hov ? UiColor::FromHex(0xFF98A6, 0.95f * a) : UiColor{0, 0, 0, 0};
            rTxt = hov ? UiColor::FromHex(0xFFE6EA, a)         : UiColor::FromHex(0xD4A8B4, a);
        }

        ui.DrawAngularPanel(rResetAllBtn.x, rResetAllBtn.y, rResetAllBtn.w, rResetAllBtn.h, 8.0f * sc,
                            rTop, rBot, rBd, rAcc);
        if (armed) {
            ui.DrawTextCenterShadowW(rResetAllBtn.x + rResetAllBtn.w * 0.5f, rResetAllBtn.y + 7.0f * sc,
                                     16.0f * sc, L"确认重置全部? (再点 / 按 R)", rTxt, true, false);
            wchar_t refLine[128];
            std::swprintf(refLine, 128, L"退还 %ls红 / %ls紫 / %ls蓝",
                          FormatCommaInt64(prog.totalSpentRedOrbs).c_str(),
                          FormatCommaInt64(prog.totalSpentPurpleOrbs).c_str(),
                          FormatCommaInt64(prog.totalSpentBlueOrbs).c_str());
            ui.DrawTextCenterShadowW(rResetAllBtn.x + rResetAllBtn.w * 0.5f, rResetAllBtn.y + 30.0f * sc,
                                     15.0f * sc, refLine, UiColor::FromHex(0xFFD68A, a), true, true);
        } else {
            ui.DrawTextCenterShadowW(rResetAllBtn.x + rResetAllBtn.w * 0.5f,
                                     rResetAllBtn.y + (rResetAllBtn.h - 18.0f * sc) * 0.46f,
                                     18.0f * sc, hasAny ? L"重置全部升级  (R)" : L"重置全部升级 (无已购)", rTxt, true, false);
        }
    }

    // =====================================================================
    // 5. RIGHT UPPER PANEL: Category-Specific Upgrade List & Visual Previews
    // =====================================================================
    UiColor panelBorder = (g_purchasePulseT > 0.01f)
        ? UiColor::FromHex(0x8CF4FF, (0.65f + 0.35f * g_purchasePulseT) * a)
        : (g_denyPulseT > 0.01f)
        ? UiColor::FromHex(0xFF4C60, (0.65f + 0.35f * g_denyPulseT) * a)
        : UiColor::FromHex(0x3A6C9C, 0.65f * a);

    ui.DrawAngularPanel(rightX, bodyY, rightW, upperH, 12.0f * sc,
                        UiColor::FromHex(0x0B1424, 0.92f * a),
                        UiColor::FromHex(0x080E1A, 0.94f * a),
                        panelBorder,
                        UiColor::FromHex(0x52D8FF, (0.72f + 0.28f * g_purchasePulseT) * a));

    // Action button & deficit state computed while building the active category
    std::wstring actionBtnLabel = L"确认升级  (Enter / 点击)";
    bool actionCanAfford = false;
    bool actionIsMaxed   = false;
    std::wstring autoDeficitHint;

    const float rx = rightX + pad;
    const float rw = rightW - pad * 2.0f;

    if (g_selectedCategory == 0 || g_selectedCategory == 1) {
        const bool isBody = (g_selectedCategory == 0);
        const int curLv   = isBody ? prog.yamatoDamageLevel : prog.mirageDamageLevel;
        const bool isMax  = (curLv >= kMaxDamageLevel);
        const float curV  = isBody ? prog.currentBodyDamage : prog.currentMirageDamage;
        const float nxtV  = isBody ? prog.nextBodyDamage    : prog.nextMirageDamage;
        const int64_t cost = isBody ? prog.nextBodyCost     : prog.nextMirageCost;
        const float deltaV = nxtV - curV;

        actionIsMaxed   = isMax;
        actionCanAfford = (!isMax && prog.redOrbs >= cost);
        if (isMax) {
            actionBtnLabel = L"已达满级 Lv.12";
        } else if (!actionCanAfford) {
            autoDeficitHint = L"红魔魂石不足，还差 " + FormatCommaInt64(cost - prog.redOrbs);
        }

        ui.DrawTextShadowW(rx, bodyY + pad - 2.0f * sc, 16.0f * sc,
                           isBody ? L"强化项目 · 阎魔刀本体独立伤害（12 阶）"
                                  : L"强化项目 · 幻影剑独立伤害（12 阶）",
                           UiColor::FromHex(0x7DAAD4, a), true, false);

        // Featured Upgrade Card
        float cardY = bodyY + pad + 28.0f * sc;
        float cardH = 124.0f * sc;
        UiColor cardTop = UiColor::FromHex(0x13243E, (0.94f) * a);
        UiColor cardBot = UiColor::FromHex(0x0D192C, (0.96f) * a);
        UiColor cardBd  = (g_purchasePulseT > 0.01f)
            ? UiColor::FromHex(0xA4F8FF, a)
            : UiColor::FromHex(0x4EC4F0, 0.85f * a);
        ui.DrawAngularPanel(rx, cardY, rw, cardH, 10.0f * sc, cardTop, cardBot, cardBd,
                            UiColor::FromHex(0x6EE8FF, a));

        if (g_purchasePulseT > 0.01f) {
            ui.DrawRect(rx + 2.0f, cardY + 2.0f, rw - 4.0f, cardH - 4.0f,
                        UiColor::FromHex(0x88F0FF, 0.24f * g_purchasePulseT * a));
        }

        // Card title row
        wchar_t cardTitle[128];
        if (isMax) {
            std::swprintf(cardTitle, 128, L"● %ls   Lv.12 (MAX)",
                          isBody ? L"阎魔刀本体伤害" : L"幻影剑单发基准 M");
        } else {
            std::swprintf(cardTitle, 128, L"● %ls   Lv.%d → Lv.%d",
                          isBody ? L"阎魔刀本体伤害" : L"幻影剑单发基准 M", curLv, curLv + 1);
        }
        ui.DrawTextShadowW(rx + 20.0f * sc, cardY + 18.0f * sc, 25.0f * sc,
                           cardTitle, UiColor::FromHex(0xFFFFFF, a), true, true);

        // Cost badge on right
        if (!isMax) {
            std::wstring costStr = FormatCommaInt64(cost);
            float cpx = 24.0f * sc;
            float cw  = ui.MeasureTextW(costStr.c_str(), cpx, true, true);
            float isz = 28.0f * sc;
            float rightEdge = rx + rw - 22.0f * sc;
            UiColor cCol = actionCanAfford ? UiColor::FromHex(0xFFE6EC, a) : UiColor::FromHex(0xFF5C6E, a);
            ui.DrawTextShadowW(rightEdge - cw, cardY + 18.0f * sc, cpx, costStr.c_str(), cCol, true, true);
            DrawSmallOrbIcon(ui, tex, rightEdge - cw - isz - 8.0f * sc, cardY + 16.0f * sc, isz, OrbKind::Red, a);
        } else {
            ui.DrawTextRightShadowW(rx + rw - 22.0f * sc, cardY + 20.0f * sc, 20.0f * sc,
                                    L"已满级", UiColor::FromHex(0x76F2B8, a), true, false);
        }

        // Stat transition row
        float statY = cardY + 66.0f * sc;
        float statPx = 21.0f * sc;
        std::wstring curStr = FormatCommaInt64(static_cast<int64_t>(std::llround(curV)));
        if (isMax) {
            std::wstring line = (isBody ? L"当前恒定面板:  " : L"当前单发基准 M:  ") + curStr + L"  （终局上限）";
            ui.DrawTextShadowW(rx + 26.0f * sc, statY, statPx, line.c_str(), UiColor::FromHex(0x88F4C8, a), true, true);
        } else {
            std::wstring nxtStr = FormatCommaInt64(static_cast<int64_t>(std::llround(nxtV)));
            std::wstring dltStr = L"(+" + FormatCommaInt64(static_cast<int64_t>(std::llround(deltaV))) + L")";
            float cx = rx + 26.0f * sc;
            const wchar_t* prefix = isBody ? L"当前面板:  " : L"当前基准 M:  ";
            ui.DrawTextShadowW(cx, statY, statPx, prefix, UiColor::FromHex(0xA4BCD8, a), false, false);
            cx += ui.MeasureTextW(prefix, statPx, false, false);
            ui.DrawTextShadowW(cx, statY, statPx, curStr.c_str(), UiColor::FromHex(0xEAF4FF, a), true, true);
            cx += ui.MeasureTextW(curStr.c_str(), statPx, true, true);
            ui.DrawTextShadowW(cx, statY, statPx, L"    →    下一阶:  ", UiColor::FromHex(0x6EB4E0, a), false, false);
            cx += ui.MeasureTextW(L"    →    下一阶:  ", statPx, false, false);
            ui.DrawTextShadowW(cx, statY, statPx, nxtStr.c_str(), UiColor::FromHex(0x66F2FF, a), true, true);
            cx += ui.MeasureTextW(nxtStr.c_str(), statPx, true, true) + 12.0f * sc;
            ui.DrawTextShadowW(cx, statY, statPx, dltStr.c_str(), UiColor::FromHex(0x6CF2A8, a), true, true);
        }

        // 12-Tier Visual Progression Ladder (2 rows x 6 cells)
        float gridY = cardY + cardH + 18.0f * sc;
        ui.DrawTextShadowW(rx, gridY, 15.5f * sc,
                           isBody ? (std::wstring(L"12 阶成长一览  ·  ") + GetBodyMilestoneText(isMax ? 12 : curLv + 1)).c_str()
                                  : L"12 阶幻影剑单发基准 M 与红魂花费一览",
                           UiColor::FromHex(0x8AB0D4, a), false, false);
        gridY += 26.0f * sc;

        float cgap = 8.0f * sc;
        float rgap = 8.0f * sc;
        float cellW = (rw - cgap * 5.0f) / 6.0f;
        float cellH = 68.0f * sc;
        for (int idx = 0; idx < 12; ++idx) {
            int row = idx / 6;
            int col = idx % 6;
            float cx = rx + col * (cellW + cgap);
            float cy = gridY + row * (cellH + rgap);
            int lv = idx + 1;
            bool done = (lv <= curLv);
            bool next = (!isMax && lv == curLv + 1);

            UiColor bg = next ? UiColor::FromHex(0x163052, 0.94f * a)
                       : done ? UiColor::FromHex(0x0E1E36, 0.90f * a)
                              : UiColor::FromHex(0x0A101E, 0.78f * a);
            UiColor bd = next ? UiColor::FromHex(0x68E8FF, 0.95f * a)
                       : done ? UiColor::FromHex(0x3684BA, 0.72f * a)
                              : UiColor::FromHex(0x223048, 0.55f * a);
            ui.DrawRect(cx, cy, cellW, cellH, bg);
            ui.DrawRectOutline(cx, cy, cellW, cellH, next ? 1.6f * sc : 1.0f * sc, bd);

            wchar_t lvLbl[16];
            std::swprintf(lvLbl, 16, L"Lv.%d", lv);
            ui.DrawTextShadowW(cx + 8.0f * sc, cy + 6.0f * sc, 14.5f * sc, lvLbl,
                               next ? UiColor::FromHex(0x78F0FF, a) : done ? UiColor::FromHex(0x98CBEF, a) : UiColor::FromHex(0x647A96, a),
                               done || next, true);

            float val = isBody ? kBodyDmg[idx] : kMirageDmg[idx];
            std::wstring valStr = FormatCommaInt64(static_cast<int64_t>(std::llround(val)));
            ui.DrawTextShadowW(cx + 8.0f * sc, cy + 25.0f * sc, 18.0f * sc, valStr.c_str(),
                               done || next ? UiColor::FromHex(0xF0F7FF, a) : UiColor::FromHex(0x6C8098, a), true, true);

            std::wstring cstStr = (idx == 0) ? L"初始" : (done ? L"已完成" : FormatCommaInt64(isBody ? kBodyCost[idx] : kMirageCost[idx]));
            ui.DrawTextRightShadowW(cx + cellW - 7.0f * sc, cy + 48.0f * sc, 12.5f * sc, cstStr.c_str(),
                                    done ? UiColor::FromHex(0x62D8A2, a) : next ? UiColor::FromHex(0xFF98A4, a) : UiColor::FromHex(0x667892, a),
                                    false, true);
        }
    } else if (g_selectedCategory == 2) {
        // Category 2: 4 Mirage Blade 1-DT Skill Cards
        int64_t skillTotalCost = 0;
        for (int i = 0; i < kMirageSkillCount; ++i) skillTotalCost += kSkillUnlockCost[i];
        wchar_t skillHdr[160];
        std::swprintf(skillHdr, 160, L"幻影剑技解锁 · 4 招 1-DT 阵型重火力（总计 %ls 红魂）",
                      FormatCommaInt64(skillTotalCost).c_str());
        ui.DrawTextShadowW(rx, bodyY + pad - 2.0f * sc, 16.0f * sc,
                           skillHdr,
                           UiColor::FromHex(0x7DAAD4, a), true, false);

        for (int i = 0; i < 4; ++i) {
            const RectF& rc = rSkillCards[i];
            bool sel      = (g_selectedSkill == i);
            bool hov      = rc.Contains(mx, my);
            bool unlocked = ((prog.unlockedSkillsMask & (1u << i)) != 0);
            int64_t cost  = kSkillUnlockCost[i];
            bool afford   = (prog.redOrbs >= cost);

            if (sel) {
                actionIsMaxed   = unlocked;
                actionCanAfford = (!unlocked && afford);
                actionBtnLabel  = unlocked ? L"该剑技已解锁" : L"解锁幻影剑技  (Enter / 点击)";
                if (!unlocked && !afford) {
                    autoDeficitHint = L"红魔魂石不足，还差 " + FormatCommaInt64(cost - prog.redOrbs);
                }
            }

            UiColor fTop = sel ? UiColor::FromHex(0x162E4E, 0.96f * a)
                         : hov ? UiColor::FromHex(0x102038, 0.92f * a)
                               : UiColor::FromHex(0x0C1526, 0.88f * a);
            UiColor fBot = sel ? UiColor::FromHex(0x0E1F36, 0.96f * a)
                               : UiColor::FromHex(0x080F1D, 0.90f * a);
            UiColor bd   = sel ? UiColor::FromHex(0x66E4FF, 0.96f * a)
                         : unlocked ? UiColor::FromHex(0x3E9A84, 0.72f * a)
                         : hov ? UiColor::FromHex(0x5288BE, 0.78f * a)
                               : UiColor::FromHex(0x283C58, 0.58f * a);

            ui.DrawAngularPanel(rc.x, rc.y, rc.w, rc.h, 8.0f * sc, fTop, fBot, bd,
                                sel ? UiColor::FromHex(0x6EE8FF, a) : UiColor{0, 0, 0, 0});

            if (sel && g_purchasePulseT > 0.01f) {
                ui.DrawRect(rc.x + 2.0f, rc.y + 2.0f, rc.w - 4.0f, rc.h - 4.0f,
                            UiColor::FromHex(0x8CF4FF, 0.24f * g_purchasePulseT * a));
            }

            if (sel) {
                ui.DrawSelectionArrow(rc.x + 14.0f * sc, rc.y + rc.h * 0.5f - 6.5f * sc, 13.0f * sc,
                                      UiColor::FromHex(0x6EE8FF, a));
            }

            float tx = rc.x + (sel ? 34.0f : 18.0f) * sc;
            float namePx = 21.0f * sc;
            ui.DrawTextShadowW(tx, rc.y + 11.0f * sc, namePx, GetSkillNameZhW(i),
                               sel ? UiColor::FromHex(0xFFFFFF, a) : UiColor::FromHex(0xDCEBFF, a), true, false);
            float zhW = ui.MeasureTextW(GetSkillNameZhW(i), namePx, true, false);
            ui.DrawTextShadowW(tx + zhW + 10.0f * sc, rc.y + 15.0f * sc, 15.5f * sc, GetSkillNameEnW(i),
                               UiColor::FromHex(0x7DA2C8, a), false, false);

            // Second line: Input & summary
            std::wstring sub = std::wstring(GetSkillInputW(i)) + L"   |   " + GetSkillSummaryW(i);
            ui.DrawTextShadowW(tx, rc.y + 42.0f * sc, 15.0f * sc, sub.c_str(),
                               UiColor::FromHex(0x9AC0E2, a), false, false);

            // Right badge: Unlocked or Red Orb cost
            float rightEdge = rc.x + rc.w - 18.0f * sc;
            if (unlocked) {
                ui.DrawTextRightShadowW(rightEdge, rc.y + (rc.h - 19.0f * sc) * 0.46f, 19.0f * sc,
                                        L"已解锁", UiColor::FromHex(0x6EF2B4, a), true, false);
            } else {
                std::wstring cStr = FormatCommaInt64(cost);
                float cpx = 21.0f * sc;
                float cw  = ui.MeasureTextW(cStr.c_str(), cpx, true, true);
                float isz = 24.0f * sc;
                UiColor cCol = afford ? UiColor::FromHex(0xFFE2E8, a) : UiColor::FromHex(0xFF5A6C, a);
                ui.DrawTextShadowW(rightEdge - cw, rc.y + (rc.h - cpx) * 0.46f, cpx, cStr.c_str(), cCol, true, true);
                DrawSmallOrbIcon(ui, tex, rightEdge - cw - isz - 7.0f * sc, rc.y + (rc.h - isz) * 0.5f, isz, OrbKind::Red, a);
            }
        }
    } else if (g_selectedCategory == 3) {
        // Category 3: DT Gauge Expansion (3..10 Runes + Authentic DMC5 DT Visual Preview + 3-Preset Table)
        const bool isMax  = (prog.dtMaxRunes >= kMaxDtRunes);
        const int32_t cost = prog.nextDtExpandCost;
        actionIsMaxed   = isMax;
        actionCanAfford = (!isMax && prog.purpleOrbs >= cost);
        actionBtnLabel  = isMax ? L"魔人槽已满 10 格" : L"扩容魔人槽 +1 格  (Enter / 点击)";
        if (!isMax && !actionCanAfford) {
            autoDeficitHint = L"紫魔魂石不足，还差 " + FormatCommaInt64(cost - prog.purpleOrbs) + L" 颗";
        }

        ui.DrawTextShadowW(rx, bodyY + pad - 2.0f * sc, 16.0f * sc,
                           L"魔人槽 (DT) 扩容 · 初始 3 格 → 满级 10 格（每阶 +1,000 DT）",
                           UiColor::FromHex(0xC696FF, a), true, false);

        // Graphical DMC5 Vergil DT Gauge Preview Box
        float prevY = bodyY + pad + 26.0f * sc;
        float prevH = 112.0f * sc;
        ui.DrawAngularPanel(rx, prevY, rw, prevH, 10.0f * sc,
                            UiColor::FromHex(0x140E28, 0.94f * a),
                            UiColor::FromHex(0x0B0818, 0.96f * a),
                            UiColor::FromHex(0x9E5CFF, (0.78f + 0.22f * g_purchasePulseT) * a),
                            UiColor::FromHex(0xC688FF, a));

        wchar_t dtHdr[128];
        if (isMax) {
            std::swprintf(dtHdr, 128, L"魔人槽容量:  10 / 10 格（10,000 DT · 已满级）");
        } else {
            std::swprintf(dtHdr, 128, L"魔人槽扩容:  %d 格 → %d 格  （+1,000 DT）", prog.dtMaxRunes, prog.dtMaxRunes + 1);
        }
        ui.DrawTextShadowW(rx + 18.0f * sc, prevY + 12.0f * sc, 21.0f * sc, dtHdr,
                           UiColor::FromHex(0xF2E6FF, a), true, true);

        if (!isMax) {
            std::wstring cStr = FormatCommaInt64(cost) + L" 颗";
            float cpx = 22.0f * sc;
            float cw = ui.MeasureTextW(cStr.c_str(), cpx, true, true);
            float isz = 26.0f * sc;
            float rightEdge = rx + rw - 18.0f * sc;
            UiColor cCol = actionCanAfford ? UiColor::FromHex(0xEED8FF, a) : UiColor::FromHex(0xFF5C6E, a);
            ui.DrawTextShadowW(rightEdge - cw, prevY + 12.0f * sc, cpx, cStr.c_str(), cCol, true, true);
            DrawSmallOrbIcon(ui, tex, rightEdge - cw - isz - 7.0f * sc, prevY + 10.0f * sc, isz, OrbKind::Purple, a);
        }

        // Authentic DMC5 Vergil DT Gauge preview centered inside preview box
        float dtScale = 1.45f * sc;
        float dtW = 0.0f, dtH = 0.0f;
        MeasureVergilDtGauge(prog.dtMaxRunes, dtScale, !isMax, dtW, dtH);
        if (dtW > rw - 64.0f * sc && dtW > 1.0f) {
            dtScale *= (rw - 64.0f * sc) / dtW;
            MeasureVergilDtGauge(prog.dtMaxRunes, dtScale, !isMax, dtW, dtH);
        }
        DtGaugeParams dp{};
        dp.maxRunes      = prog.dtMaxRunes;
        dp.currentRunes  = static_cast<float>(prog.dtMaxRunes);
        dp.flashAlpha    = g_purchasePulseT;
        dp.animTimeSec   = g_animClockSec;
        dp.baseX         = rx + (rw - dtW) * 0.5f;
        dp.baseY         = prevY + 46.0f * sc + std::max(0.0f, (58.0f * sc - dtH) * 0.5f);
        dp.scale         = dtScale;
        dp.masterAlpha   = a;
        dp.showNextGhost = !isMax;
        DrawVergilDtGauge(ui, tex, dp);

        // Read-only display of the installed Purple Orb preset & its 7-tier (3->10 runes) cost table
        const int activePreset = std::max(0, std::min(kDtPresetCount - 1, prog.purpleOrbPreset));

        float tblHdrY = prevY + prevH + 16.0f * sc;
        wchar_t presetHdr[160];
        std::swprintf(presetHdr, 160, L"当前已安装紫魔魂石档位：%ls（满 10 格共 %d 颗）  ·  7 阶（3→10 格）消耗表",
                      GetPurplePresetNameW(activePreset), GetDtPresetTotalCost(activePreset));
        ui.DrawTextShadowW(rx, tblHdrY, 16.5f * sc, presetHdr, UiColor::FromHex(0xDEC0FF, a), true, false);

        float cardY = tblHdrY + 28.0f * sc;
        float cardH = 104.0f * sc;
        ui.DrawAngularPanel(rx, cardY, rw, cardH, 9.0f * sc,
                            UiColor::FromHex(0x130E24, 0.92f * a),
                            UiColor::FromHex(0x0B0917, 0.94f * a),
                            UiColor::FromHex(0x6D48A8, 0.72f * a),
                            UiColor::FromHex(0xB67AFF, 0.85f * a));

        int nextTierIdx = prog.dtMaxRunes - kMinDtRunes; // 0..7
        float innerPadX = 12.0f * sc;
        float innerPadY = 12.0f * sc;
        float cellGap   = 8.0f * sc;
        float cellW     = (rw - innerPadX * 2.0f - cellGap * (kDtExpandTiers - 1)) / static_cast<float>(kDtExpandTiers);
        float cellH     = cardH - innerPadY * 2.0f;

        for (int t = 0; t < kDtExpandTiers; ++t) {
            float cx = rx + innerPadX + t * (cellW + cellGap);
            float cy = cardY + innerPadY;
            bool done = (t < nextTierIdx);
            bool cur  = (t == nextTierIdx && !isMax);

            UiColor cBg = done ? UiColor::FromHex(0x102621, 0.90f * a)
                        : cur  ? UiColor::FromHex(0x2D1852, 0.95f * a)
                               : UiColor::FromHex(0x111528, 0.86f * a);
            UiColor cBd = done ? UiColor::FromHex(0x46B88C, 0.82f * a)
                        : cur  ? UiColor::FromHex(0xFFD978, 0.98f * a)
                               : UiColor::FromHex(0x423E66, 0.68f * a);
            ui.DrawRect(cx, cy, cellW, cellH, cBg);
            ui.DrawRectOutline(cx, cy, cellW, cellH, cur ? 1.8f * sc : 1.0f * sc, cBd);

            wchar_t tierLbl[24];
            std::swprintf(tierLbl, 24, L"%d → %d 格", 3 + t, 4 + t);
            ui.DrawTextCenterShadowW(cx + cellW * 0.5f, cy + 7.0f * sc, 14.0f * sc, tierLbl,
                                     done ? UiColor::FromHex(0x88DFBA, a)
                                   : cur  ? UiColor::FromHex(0xFFE8A6, a)
                                          : UiColor::FromHex(0x9FAAC4, a),
                                     cur, true);

            wchar_t costLbl[24];
            std::swprintf(costLbl, 24, L"%d 颗", kDtExpandCost[activePreset][t]);
            ui.DrawTextCenterShadowW(cx + cellW * 0.5f, cy + 31.0f * sc, 20.5f * sc, costLbl,
                                     done ? UiColor::FromHex(0xA4F0CE, a)
                                   : cur  ? UiColor::FromHex(0xFFF3CC, a)
                                          : UiColor::FromHex(0xE2CEFF, a),
                                     true, true);

            const wchar_t* stTxt = done ? L"已解锁" : (cur ? L"下一阶" : L"未解锁");
            UiColor stCol = done ? UiColor::FromHex(0x5CD6A2, a)
                          : cur  ? UiColor::FromHex(0xFFD670, a)
                                 : UiColor::FromHex(0x7682A0, a);
            ui.DrawTextCenterShadowW(cx + cellW * 0.5f, cy + cellH - 21.0f * sc, 13.0f * sc, stTxt, stCol, cur, false);
        }

        float hintY = cardY + cardH + 14.0f * sc;
        ui.DrawTextShadowW(rx, hintY, 15.0f * sc,
                           L"如需变更紫魂档位，请重新运行安装/配置脚本（Install_Mod.bat / Configure_Mod.bat，仅影响未解锁阶梯）。",
                           UiColor::FromHex(0x9AA8C4, a), false, false);
    } else if (g_selectedCategory == kCatOther) {
        // Category 4: Other - Yamato Portal
        const bool unlocked = ((prog.unlockedSkillsMask & kSkillMaskPortal) != 0);
        actionIsMaxed   = unlocked;
        actionCanAfford = (!unlocked && prog.redOrbs >= kPortalUnlockCost);
        actionBtnLabel  = unlocked ? L"空间传送门已解锁" : L"解锁空间传送门  (Enter / 点击)";
        if (!unlocked && !actionCanAfford) {
            autoDeficitHint = L"红魔魂石不足，还差 " + FormatCommaInt64(kPortalUnlockCost - prog.redOrbs) + L" 颗";
        }

        ui.DrawTextShadowW(rx, bodyY + pad - 2.0f * sc, 16.0f * sc,
                           L"其他",
                           UiColor::FromHex(0x7FE0FF, a), true, false);

        // Main portal card: title + price / unlocked badge
        float pCardY = bodyY + pad + 26.0f * sc;
        float pCardH = 66.0f * sc;
        ui.DrawAngularPanel(rx, pCardY, rw, pCardH, 10.0f * sc,
                            UiColor::FromHex(0x0E2036, 0.95f * a),
                            UiColor::FromHex(0x081120, 0.96f * a),
                            UiColor::FromHex(0x4FB8FF, (0.78f + 0.22f * g_purchasePulseT) * a),
                            UiColor::FromHex(0x8CE4FF, a));

        if (g_purchasePulseT > 0.01f) {
            ui.DrawRect(rx + 2.0f, pCardY + 2.0f, rw - 4.0f, pCardH - 4.0f,
                        UiColor::FromHex(0x8CF4FF, 0.20f * g_purchasePulseT * a));
        }

        const float pTitlePx = 22.0f * sc;
        ui.DrawTextShadowW(rx + 18.0f * sc, pCardY + 20.0f * sc, pTitlePx, L"空间传送门",
                           UiColor::FromHex(0xFFFFFF, a), true, true);
        float pTitleW = ui.MeasureTextW(L"空间传送门", pTitlePx, true, true);
        ui.DrawTextShadowW(rx + 18.0f * sc + pTitleW + 10.0f * sc, pCardY + 24.0f * sc, 16.0f * sc,
                           L"YAMATO PORTAL", UiColor::FromHex(0x7FB6E0, a), false, false);

        float pRightEdge = rx + rw - 18.0f * sc;
        if (unlocked) {
            ui.DrawTextRightShadowW(pRightEdge, pCardY + 22.0f * sc, 20.0f * sc,
                                    L"已解锁", UiColor::FromHex(0x6EF2B4, a), true, false);
        } else {
            std::wstring cStr = FormatCommaInt64(kPortalUnlockCost);
            float cpx = 22.0f * sc;
            float cw  = ui.MeasureTextW(cStr.c_str(), cpx, true, true);
            float isz = 26.0f * sc;
            UiColor cCol = actionCanAfford ? UiColor::FromHex(0xFFE2E8, a) : UiColor::FromHex(0xFF5C6E, a);
            ui.DrawTextShadowW(pRightEdge - cw, pCardY + 20.0f * sc, cpx, cStr.c_str(), cCol, true, true);
            DrawSmallOrbIcon(ui, tex, pRightEdge - cw - isz - 7.0f * sc, pCardY + 18.0f * sc, isz, OrbKind::Red, a);
        }
    } else if (g_selectedCategory == kCatBlueHp) {
        // Category 6: Blue Orb MaxHP Expansion (BalanceRevision=3; Lv.0..10, +30 MaxHP per level)
        const bool isMax     = (prog.blueHpLevel >= kMaxBlueHpLevel);
        const int32_t cost   = prog.nextBlueExpandCost;
        const int64_t curHp  = static_cast<int64_t>(std::llround(prog.currentBlueBonusHp));
        const int64_t stepHp = static_cast<int64_t>(std::llround(kBlueHpPerLevel));
        const int64_t maxHp  = static_cast<int64_t>(std::llround(static_cast<float>(kMaxBlueHpLevel) * kBlueHpPerLevel));

        actionIsMaxed   = isMax;
        actionCanAfford = (!isMax && prog.blueOrbs >= cost);
        actionBtnLabel  = isMax ? L"生命上限已满 Lv.10" : L"扩容生命上限 +30 MaxHP  (Enter / 点击)";
        if (!isMax && !actionCanAfford) {
            autoDeficitHint = L"蓝魔魂石不足，还差 " +
                              FormatCommaInt64(static_cast<int64_t>(cost) - static_cast<int64_t>(prog.blueOrbs)) + L" 颗";
        }

        ui.DrawTextShadowW(rx, bodyY + pad - 2.0f * sc, 16.0f * sc,
                           L"蓝魔魂石 · 生命上限扩容（10 阶 · 每阶 +30 MaxHP）",
                           UiColor::FromHex(0x8EB8FF, a), true, false);

        // Featured Upgrade Card (same metrics as the Body / Mirage cards)
        float cardY = bodyY + pad + 26.0f * sc;
        float cardH = kBlueCardH * sc;
        ui.DrawAngularPanel(rx, cardY, rw, cardH, 10.0f * sc,
                            UiColor::FromHex(0x121E44, 0.94f * a),
                            UiColor::FromHex(0x0A1228, 0.96f * a),
                            UiColor::FromHex(0x5A8CFF, (0.85f + 0.15f * g_purchasePulseT) * a),
                            UiColor::FromHex(0x8EC0FF, a));

        if (g_purchasePulseT > 0.01f) {
            ui.DrawRect(rx + 2.0f, cardY + 2.0f, rw - 4.0f, cardH - 4.0f,
                        UiColor::FromHex(0x8CC4FF, 0.24f * g_purchasePulseT * a));
        }

        wchar_t cardTitle[128];
        if (isMax) {
            std::swprintf(cardTitle, 128, L"● 生命上限扩容   Lv.%d / %d (MAX)",
                          prog.blueHpLevel, kMaxBlueHpLevel);
        } else {
            std::swprintf(cardTitle, 128, L"● 生命上限扩容   Lv.%d / %d",
                          prog.blueHpLevel, kMaxBlueHpLevel);
        }
        ui.DrawTextShadowW(rx + 20.0f * sc, cardY + 18.0f * sc, 25.0f * sc,
                           cardTitle, UiColor::FromHex(0xFFFFFF, a), true, true);

        // Next-tier Blue Orb cost badge (ice blue)
        if (!isMax) {
            std::wstring cStr = FormatCommaInt64(cost);
            float cpx = 24.0f * sc;
            float cw  = ui.MeasureTextW(cStr.c_str(), cpx, true, true);
            float isz = 28.0f * sc;
            float rightEdge = rx + rw - 22.0f * sc;
            UiColor cCol = actionCanAfford ? UiColor::FromHex(0xBFE4FF, a) : UiColor::FromHex(0xFF5C6E, a);
            ui.DrawTextShadowW(rightEdge - cw, cardY + 18.0f * sc, cpx, cStr.c_str(), cCol, true, true);
            DrawSmallOrbIcon(ui, tex, rightEdge - cw - isz - 8.0f * sc, cardY + 16.0f * sc, isz, OrbKind::Blue, a);
        } else {
            ui.DrawTextRightShadowW(rx + rw - 22.0f * sc, cardY + 20.0f * sc, 20.0f * sc,
                                    L"已满级", UiColor::FromHex(0x76F2B8, a), true, false);
        }

        // Stat transition row: +Y MaxHP -> +(Y+30) MaxHP   (MAX: +300 MaxHP (MAX))
        float statY  = cardY + 66.0f * sc;
        float statPx = 21.0f * sc;
        if (isMax) {
            std::wstring line = L"+" + FormatCommaInt64(maxHp) + L" MaxHP (MAX)";
            ui.DrawTextShadowW(rx + 26.0f * sc, statY, statPx, line.c_str(),
                               UiColor::FromHex(0x88F4C8, a), true, true);
        } else {
            std::wstring curStr = L"+" + FormatCommaInt64(curHp) + L" MaxHP";
            std::wstring nxtStr = L"+" + FormatCommaInt64(curHp + stepHp) + L" MaxHP";
            std::wstring dltStr = L"(+" + FormatCommaInt64(stepHp) + L")";
            float cx = rx + 26.0f * sc;
            ui.DrawTextShadowW(cx, statY, statPx, curStr.c_str(), UiColor::FromHex(0xEAF4FF, a), true, true);
            cx += ui.MeasureTextW(curStr.c_str(), statPx, true, true);
            const wchar_t* arrowTxt = L"    →    ";
            ui.DrawTextShadowW(cx, statY, statPx, arrowTxt, UiColor::FromHex(0x6EB4E0, a), false, false);
            cx += ui.MeasureTextW(arrowTxt, statPx, false, false);
            ui.DrawTextShadowW(cx, statY, statPx, nxtStr.c_str(), UiColor::FromHex(0x8EC8FF, a), true, true);
            cx += ui.MeasureTextW(nxtStr.c_str(), statPx, true, true) + 12.0f * sc;
            ui.DrawTextShadowW(cx, statY, statPx, dltStr.c_str(), UiColor::FromHex(0x6CF2A8, a), true, true);
        }

        // 10-tier Blue Orb cost ladder under the installed preset
        const int activePreset = std::max(0, std::min(kBluePresetCount - 1, prog.blueOrbPreset));
        float ladderHdrY = cardY + cardH + 16.0f * sc;
        wchar_t ladderHdr[160];
        std::swprintf(ladderHdr, 160, L"10 阶蓝魂消耗一览  ·  当前档位：%ls（满 10 阶共 %d 颗）",
                      GetBluePresetNameW(activePreset), GetBluePresetTotalCost(activePreset));
        ui.DrawTextShadowW(rx, ladderHdrY, 15.5f * sc, ladderHdr, UiColor::FromHex(0x9CC0F0, a), false, false);

        float ladderY = ladderHdrY + 26.0f * sc;
        float ladderH = kBlueLadderH * sc;
        float cellGap = 8.0f * sc;
        float cellW   = (rw - cellGap * static_cast<float>(kMaxBlueHpLevel - 1)) / static_cast<float>(kMaxBlueHpLevel);
        for (int t = 0; t < kMaxBlueHpLevel; ++t) {
            float cx = rx + static_cast<float>(t) * (cellW + cellGap);
            bool done = (t < prog.blueHpLevel);
            bool cur  = (t == prog.blueHpLevel && !isMax);

            UiColor cBg = done ? UiColor::FromHex(0x102621, 0.90f * a)
                        : cur  ? UiColor::FromHex(0x16264E, 0.95f * a)
                               : UiColor::FromHex(0x0E1428, 0.86f * a);
            UiColor cBd = done ? UiColor::FromHex(0x46B88C, 0.82f * a)
                        : cur  ? UiColor::FromHex(0x8EC8FF, 0.98f * a)
                               : UiColor::FromHex(0x2E3A5C, 0.68f * a);
            ui.DrawRect(cx, ladderY, cellW, ladderH, cBg);
            ui.DrawRectOutline(cx, ladderY, cellW, ladderH, cur ? 1.8f * sc : 1.0f * sc, cBd);

            wchar_t tierLbl[24];
            std::swprintf(tierLbl, 24, L"Lv.%d", t + 1);
            ui.DrawTextCenterShadowW(cx + cellW * 0.5f, ladderY + 6.0f * sc, 13.5f * sc, tierLbl,
                                     done ? UiColor::FromHex(0x88DFBA, a)
                                          : cur ? UiColor::FromHex(0xBFE4FF, a)
                                                : UiColor::FromHex(0x9FAAC4, a),
                                     cur, true);

            wchar_t hpLbl[24];
            std::swprintf(hpLbl, 24, L"+%d", static_cast<int>((t + 1) * stepHp));
            ui.DrawTextCenterShadowW(cx + cellW * 0.5f, ladderY + 23.0f * sc, 13.0f * sc, hpLbl,
                                     done ? UiColor::FromHex(0xA4F0CE, a)
                                          : cur ? UiColor::FromHex(0xD6ECFF, a)
                                                : UiColor::FromHex(0x8FA2C2, a),
                                     false, true);

            wchar_t costLbl[24];
            std::swprintf(costLbl, 24, L"%d 颗", kBlueExpandCost[activePreset][t]);
            ui.DrawTextCenterShadowW(cx + cellW * 0.5f, ladderY + 38.0f * sc, 18.0f * sc, costLbl,
                                     done ? UiColor::FromHex(0xA4F0CE, a)
                                          : cur ? UiColor::FromHex(0xEAF6FF, a)
                                                : UiColor::FromHex(0xBFD4F4, a),
                                     true, true);

            const wchar_t* stTxt = done ? L"已解锁" : (cur ? L"下一阶" : L"未解锁");
            UiColor stCol = done ? UiColor::FromHex(0x5CD6A2, a)
                          : cur  ? UiColor::FromHex(0x8EC8FF, a)
                                 : UiColor::FromHex(0x7682A0, a);
            ui.DrawTextCenterShadowW(cx + cellW * 0.5f, ladderY + ladderH - 19.0f * sc, 12.5f * sc, stTxt, stCol, cur, false);
        }

        // BlueOrbPreset switch item (click to switch; only affects FUTURE tiers)
        float chipHdrY = ladderY + ladderH + 16.0f * sc;
        ui.DrawTextShadowW(rx, chipHdrY, 15.0f * sc,
                           L"蓝魔魂石档位切换（点击切换 · 仅影响未解锁阶梯，已购阶数与实付花费永不变更）",
                           UiColor::FromHex(0x9CC0F0, a), false, false);

        for (int i = 0; i < kBluePresetCount; ++i) {
            const RectF& rc = rBluePresetBtns[i];
            bool active = (i == activePreset);
            bool hov    = rc.Contains(mx, my);
            UiColor fTop = active ? UiColor::FromHex(0x1A2C5C, 0.96f * a)
                         : hov    ? UiColor::FromHex(0x141E3C, 0.92f * a)
                                  : UiColor::FromHex(0x0C1428, 0.86f * a);
            UiColor fBot = active ? UiColor::FromHex(0x101C3E, 0.96f * a) : UiColor::FromHex(0x080E1C, 0.90f * a);
            UiColor bd   = active ? UiColor::FromHex(0x8EC8FF, 0.98f * a)
                         : hov    ? UiColor::FromHex(0x5A84C8, 0.80f * a)
                                  : UiColor::FromHex(0x2C3A5C, 0.62f * a);
            ui.DrawAngularPanel(rc.x, rc.y, rc.w, rc.h, 7.0f * sc, fTop, fBot, bd,
                                active ? UiColor::FromHex(0x8EC8FF, a) : UiColor{0, 0, 0, 0});

            wchar_t chipTxt[64];
            std::swprintf(chipTxt, 64, L"%ls · 满 10 阶 %d 颗%ls",
                          GetBluePresetNameW(i), GetBluePresetTotalCost(i),
                          (i == 1) ? L"（默认）" : L"");
            ui.DrawTextCenterShadowW(rc.x + rc.w * 0.5f, rc.y + (rc.h - 16.0f * sc) * 0.46f, 16.0f * sc,
                                     chipTxt,
                                     active ? UiColor::FromHex(0xFFFFFF, a) : UiColor::FromHex(0xB8CCE8, a),
                                     active, true);
        }
    }

    // =====================================================================
    // 6. RIGHT LOWER PANEL: Detail, Computed Previews & Confirm Action Button
    // =====================================================================
    ui.DrawAngularPanel(rightX, detailY, rightW, detailH, 12.0f * sc,
                        UiColor::FromHex(0x0A1322, 0.94f * a),
                        UiColor::FromHex(0x070C16, 0.96f * a),
                        UiColor::FromHex(0x366494, 0.68f * a),
                        UiColor::FromHex(0x4CC8FF, 0.72f * a));

    float dy = detailY + pad;
    if (g_selectedCategory == 0) {
        bool isMax = (prog.yamatoDamageLevel >= kMaxDamageLevel);
        float cD = prog.currentBodyDamage;
        float nD = prog.nextBodyDamage;
        ui.DrawTextShadowW(rx, dy, 18.0f * sc,
                           L"实战派生伤害实算预览（完全独立，不受原版传奇等级影响）",
                           UiColor::FromHex(0x78DCFF, a), true, false);
        dy += 34.0f * sc;

        auto drawPreviewLine = [&](float lx, float ly, const wchar_t* name, float mul) {
            int64_t cv = static_cast<int64_t>(std::llround(cD * mul));
            int64_t nv = static_cast<int64_t>(std::llround(nD * mul));
            wchar_t mulBuf[32];
            std::swprintf(mulBuf, 32, L" (%.2fx)", mul);
            std::wstring sLine = std::wstring(name) + mulBuf + L":  " + FormatCommaInt64(cv);
            if (!isMax) sLine += L"  →  " + FormatCommaInt64(nv);
            ui.DrawTextShadowW(lx, ly, 17.5f * sc, sLine.c_str(), UiColor::FromHex(0xDCEBFF, a), false, true);
        };
        float col2X = rx + rw * 0.50f;
        drawPreviewLine(rx,    dy,              L"· 居合拔刀一闪", g_cfg.comboA1DamageMul);
        drawPreviewLine(col2X, dy,              L"· 疾走居合", g_cfg.rapidSlashDamageMul);
        drawPreviewLine(rx,    dy + 30.0f * sc, L"· 普通次元斩 JC", g_cfg.jcBaseDamageMul);
        drawPreviewLine(col2X, dy + 30.0f * sc, L"· 单发完美 JJC", g_cfg.jjc12DamageMul);
        drawPreviewLine(rx,    dy + 60.0f * sc, L"· 三连完美 JJC 总伤",
                        g_cfg.jjc12DamageMul * 2.0f + g_cfg.jjc3FinisherDamageMul);
    } else if (g_selectedCategory == 1) {
        bool isMax = (prog.mirageDamageLevel >= kMaxDamageLevel);
        float cM = prog.currentMirageDamage;
        float nM = prog.nextMirageDamage;
        const float cd = (g_cfg.mirageNormalCooldownSec > 0.01f) ? g_cfg.mirageNormalCooldownSec : 0.12f;
        // BalanceRevision=3 skill totals derived from kMirageSkillDmgMul (1.1x / 8.5x / 3.5x / 2.0x)
        const float spiralFull  = 24.0f * kMirageSkillDmgMul[0];
        const float blisterFull = 8.0f  * kMirageSkillDmgMul[1];
        const float stormFull   = 6.0f  * kMirageSkillDmgMul[2];
        const float rainFull    = 10.0f * kMirageSkillDmgMul[3];

        wchar_t mHdr[160];
        std::swprintf(mHdr, 160, L"幻影剑各招式伤害实算预览（普射 CD %.2fs · 击中回 DT=0）",
                      static_cast<double>(cd));
        ui.DrawTextShadowW(rx, dy, 18.0f * sc, mHdr, UiColor::FromHex(0x78DCFF, a), true, false);
        dy += 34.0f * sc;

        auto drawMPreview = [&](float lx, float ly, const wchar_t* lbl, float mul) {
            int64_t cv = static_cast<int64_t>(std::llround(cM * mul));
            int64_t nv = static_cast<int64_t>(std::llround(nM * mul));
            std::wstring sLine = std::wstring(lbl) + L":  " + FormatCommaInt64(cv);
            if (!isMax) sLine += L"  →  " + FormatCommaInt64(nv);
            ui.DrawTextShadowW(lx, ly, 17.5f * sc, sLine.c_str(), UiColor::FromHex(0xDCEBFF, a), false, true);
        };
        wchar_t dpsLbl[64], spLbl[64], blLbl[64], stLbl[64], hrLbl[64];
        std::swprintf(dpsLbl, 64, L"· 幻影剑极限 DPS (%.1f发/s)", static_cast<double>(1.0f / cd));
        std::swprintf(spLbl,  64, L"· 环形幻剑阵满 24 段 (%.1fx M)", static_cast<double>(spiralFull));
        std::swprintf(blLbl,  64, L"· 急袭幻剑阵 8 把全中 (%.1fx M)", static_cast<double>(blisterFull));
        std::swprintf(stLbl,  64, L"· 怒风幻剑阵 6 把全中 (%.1fx M)", static_cast<double>(stormFull));
        std::swprintf(hrLbl,  64, L"· 暴雨幻剑阵单体 10 把 (%.1fx M)", static_cast<double>(rainFull));
        float col2X = rx + rw * 0.50f;
        drawMPreview(rx,    dy,              L"· 幻影剑单发 (1.0x M)", kMirageNormalDmgMul);
        drawMPreview(col2X, dy,              dpsLbl, 1.0f / cd);
        drawMPreview(rx,    dy + 30.0f * sc, spLbl, spiralFull);
        drawMPreview(col2X, dy + 30.0f * sc, blLbl, blisterFull);
        drawMPreview(rx,    dy + 60.0f * sc, stLbl, stormFull);
        drawMPreview(col2X, dy + 60.0f * sc, hrLbl, rainFull);
    } else if (g_selectedCategory == 2) {
        int idx = std::max(0, std::min(3, g_selectedSkill));
        float m = prog.currentMirageDamage;
        float perMul = kMirageSkillDmgMul[idx];
        // BalanceRevision=3: hit/blade counts x per-hit multiplier (24 / 8 / 6 / 10 x 1.1 / 8.5 / 3.5 / 2.0)
        const int hitCount = (idx == 0) ? 24 : (idx == 1) ? 8 : (idx == 2) ? 6 : 10;
        float fullMul = static_cast<float>(hitCount) * perMul;

        std::wstring hdr = std::wstring(GetSkillNameZhW(idx)) + L" (" + GetSkillNameEnW(idx) + L")  ·  " + GetSkillInputW(idx);
        ui.DrawTextShadowW(rx, dy, 19.0f * sc, hdr.c_str(), UiColor::FromHex(0x78DCFF, a), true, false);
        dy += 34.0f * sc;

        ui.DrawTextShadowW(rx, dy, 16.5f * sc, GetSkillDetailW(idx), UiColor::FromHex(0xC8DDF2, a), false, false);
        dy += 36.0f * sc;

        wchar_t dmgLine[160];
        std::swprintf(dmgLine, 160,
                      L"当前幻影剑 Lv.%d (M=%ls) 实算：单段/单把 %.1fx M = %ls    |    %ls = %ls",
                      prog.mirageDamageLevel,
                      FormatCommaInt64(static_cast<int64_t>(std::llround(m))).c_str(),
                      perMul,
                      FormatCommaInt64(static_cast<int64_t>(std::llround(m * perMul))).c_str(),
                      (idx == 3) ? L"单体10把参考" : L"理论全中总伤",
                      FormatCommaInt64(static_cast<int64_t>(std::llround(m * fullMul))).c_str());
        ui.DrawTextShadowW(rx, dy, 17.5f * sc, dmgLine, UiColor::FromHex(0x88F2C8, a), true, true);
    } else if (g_selectedCategory == 3) {
        ui.DrawTextShadowW(rx, dy, 18.5f * sc,
                           L"紫魔魂石获取规则（仅阎魔刀击杀粉碎者必掉 · 无幸存者等级乘数）",
                           UiColor::FromHex(0xD29EFF, a), true, false);
        dy += 34.0f * sc;
        ui.DrawTextShadowW(rx, dy, 17.0f * sc,
                           L"· 普通粉碎者（Demolisher）：必掉 1 颗紫魔魂石  +  1,000 × 幸存者倍率 红魔魂石",
                           UiColor::FromHex(0xDCE8F8, a), false, true);
        ui.DrawTextShadowW(rx, dy + 28.0f * sc, 17.0f * sc,
                           L"· 精英粉碎者（警长死囚 / 竞技场变体）：必掉 2 颗紫魔魂石；畸怪巨型首领（Holler 等）：必掉 3 颗",
                           UiColor::FromHex(0xDCE8F8, a), false, true);
        ui.DrawTextShadowW(rx, dy + 56.0f * sc, 16.0f * sc,
                           L"· 严禁逃课：越野车撞死、尖刺摔落、枪械/爆炸物/燃烧瓶/NPC 击杀均不计入阎魔刀掉落。",
                           UiColor::FromHex(0x9CB4D0, a), false, false);
        // BalanceRevision=3: purple preset totals + DT auto-heal description
        ui.DrawTextShadowW(rx, dy + 84.0f * sc, 16.0f * sc,
                           L"· 三档紫魂总计：稳健 18 / 耐玩 26（默认）/ 硬核 45 颗（档位仅影响未解锁阶梯）。",
                           UiColor::FromHex(0xDEC0FF, a), false, true);
        wchar_t healLine[224];
        std::swprintf(healLine, 224,
                      L"· DT 自动回血（Rev 3）%ls：HP < %.0f%% MaxHP 时每秒消耗 %.2f DT、恢复 %.0f%% MaxHP，始终保留 ≥ %.2f DT。",
                      g_cfg.dtAutoHealEnable ? L"已启用" : L"已关闭",
                      static_cast<double>(g_cfg.dtAutoHealHpThreshold) * 100.0,
                      static_cast<double>(g_cfg.dtAutoHealDtPerSec),
                      static_cast<double>(g_cfg.dtAutoHealHpFracPerSec) * 100.0,
                      static_cast<double>(g_cfg.dtAutoHealMinReserveDt));
        ui.DrawTextShadowW(rx, dy + 112.0f * sc, 16.0f * sc, healLine,
                           UiColor::FromHex(0xC8B4F0, a), false, true);
    } else if (g_selectedCategory == kCatOther) {
        // Category 4: Other - Yamato Portal usage note
        ui.DrawTextShadowW(rx, dy, 18.5f * sc,
                           L"空间传送门",
                           UiColor::FromHex(0x78DCFF, a), true, false);
        dy += 34.0f * sc;
        wchar_t portalLine[160];
        std::swprintf(portalLine, 160, L"在地图上设置标记后，长按 X 开启传送门（一次性解锁：%ls 红魔魂石）",
                      FormatCommaInt64(kPortalUnlockCost).c_str());
        ui.DrawTextShadowW(rx, dy, 17.0f * sc, portalLine,
                           UiColor::FromHex(0xDCE8F8, a), false, false);
    } else if (g_selectedCategory == kCatBlueHp) {
        // Category 6: Blue Orb MaxHP expansion rules (BalanceRevision=3)
        ui.DrawTextShadowW(rx, dy, 18.5f * sc,
                           L"蓝魔魂石获取规则（仅阎魔刀击杀 · 无幸存者等级乘数 · 无敌人等级/NG+ 缩放）",
                           UiColor::FromHex(0x8EB8FF, a), true, false);
        dy += 34.0f * sc;
        ui.DrawTextShadowW(rx, dy, 17.0f * sc,
                           L"· Alpha Volatile（变异自爆者）：必掉 1 颗蓝魔魂石；剧情 / 悬赏 Boss：必掉 2 颗蓝魔魂石。",
                           UiColor::FromHex(0xDCE8F8, a), false, true);
        ui.DrawTextShadowW(rx, dy + 28.0f * sc, 17.0f * sc,
                           L"· 每阶 +30 MaxHP，满 10 阶共 +300 MaxHP；单步撤销按该阶实付蓝魂精确退还。",
                           UiColor::FromHex(0xDCE8F8, a), false, true);
        ui.DrawTextShadowW(rx, dy + 56.0f * sc, 16.0f * sc,
                           L"· 三档蓝魂总计：稳健 25 / 耐玩 42（默认）/ 硬核 76 颗（点击上方档位切换，仅影响未解锁阶梯）。",
                           UiColor::FromHex(0xB8D4FF, a), false, true);
        ui.DrawTextShadowW(rx, dy + 84.0f * sc, 16.0f * sc,
                           L"· 严禁逃课：越野车撞死、尖刺摔落、枪械/爆炸物/燃烧瓶/NPC 击杀均不计入阎魔刀掉落。",
                           UiColor::FromHex(0x9CB4D0, a), false, false);
    }

    // Bottom Status / Deficit Hint banner (clean full-width line right above the action buttons)
    float statusLineY = rConfirmBtn.y - 28.0f * sc;
    if (!g_feedbackMsg.empty()) {
        UiColor fc = g_feedbackIsSuccess ? UiColor::FromHex(0x74F6BC, a)
                   : g_feedbackIsError   ? UiColor::FromHex(0xFF6678, a)
                                         : UiColor::FromHex(0xFFD888, a);
        ui.DrawTextShadowW(rx, statusLineY, 17.5f * sc, g_feedbackMsg.c_str(), fc, true, true);
    } else if (!autoDeficitHint.empty()) {
        ui.DrawTextShadowW(rx, statusLineY, 17.5f * sc, autoDeficitHint.c_str(),
                           UiColor::FromHex(0xFF7080, a), true, true);
    }

    // Bottom-left compact hotkey guide (left of Undo button)
    float botRowY = rConfirmBtn.y + (rConfirmBtn.h - 15.5f * sc) * 0.46f;
    ui.DrawTextShadowW(rx, botRowY, 15.5f * sc,
                       L"Backspace 撤销单阶 · R 重置全部 · Enter 升级 · ESC 返回",
                       UiColor::FromHex(0x7C96B4, a), false, false);

    // Per-item Undo button (directly left of Confirm Upgrade button)
    {
        bool canUndo = false;
        std::wstring undoLabel;
        if (g_selectedCategory == 0) {
            canUndo = (prog.yamatoDamageLevel > 1 && prog.lastBodyRefundCost > 0);
            undoLabel = canUndo
                ? (L"撤销一阶 (+" + FormatCommaInt64(prog.lastBodyRefundCost) + L" 红魂)")
                : L"撤销一阶 (初始 Lv.1)";
        } else if (g_selectedCategory == 1) {
            canUndo = (prog.mirageDamageLevel > 1 && prog.lastMirageRefundCost > 0);
            undoLabel = canUndo
                ? (L"撤销一阶 (+" + FormatCommaInt64(prog.lastMirageRefundCost) + L" 红魂)")
                : L"撤销一阶 (初始 Lv.1)";
        } else if (g_selectedCategory == 2) {
            int sIdx = std::max(0, std::min(kMirageSkillCount - 1, g_selectedSkill));
            canUndo = ((prog.unlockedSkillsMask & (1u << sIdx)) != 0);
            undoLabel = canUndo
                ? (L"撤销解锁 (+" + FormatCommaInt64(kSkillUnlockCost[sIdx]) + L" 红魂)")
                : L"撤销解锁 (尚未解锁)";
        } else if (g_selectedCategory == 3) {
            canUndo = (prog.dtMaxRunes > kMinDtRunes && prog.lastDtRefundCost > 0);
            undoLabel = canUndo
                ? (L"撤销一格 (+" + FormatCommaInt64(prog.lastDtRefundCost) + L" 紫魂)")
                : L"撤销一格 (初始 3 格)";
        } else if (g_selectedCategory == kCatOther) {
            canUndo = ((prog.unlockedSkillsMask & kSkillMaskPortal) != 0);
            undoLabel = canUndo
                ? (L"撤销解锁 (+" + FormatCommaInt64(kPortalUnlockCost) + L" 红魂)")
                : L"撤销解锁 (尚未解锁)";
        } else {
            // Category 6: Blue Orb MaxHP single-step refund preview (exact paid cost of the last tier)
            canUndo = (prog.blueHpLevel > 0 && prog.lastBlueRefundCost > 0);
            undoLabel = canUndo
                ? (L"撤销一阶 (+" + FormatCommaInt64(prog.lastBlueRefundCost) + L" 蓝魂)")
                : L"撤销一阶 (初始 Lv.0)";
        }

        bool undoHov = rUndoBtn.Contains(mx, my);
        UiColor uTop, uBot, uBd, uAcc, uTxt;
        if (!canUndo) {
            uTop = UiColor::FromHex(0x0D131F, 0.80f * a);
            uBot = UiColor::FromHex(0x090D16, 0.84f * a);
            uBd  = UiColor::FromHex(0x2D3C52, 0.55f * a);
            uAcc = UiColor{0, 0, 0, 0};
            uTxt = UiColor::FromHex(0x64768E, 0.88f * a);
        } else {
            uTop = undoHov ? UiColor::FromHex(0x3C2A1A, 0.96f * a) : UiColor::FromHex(0x261B14, 0.92f * a);
            uBot = undoHov ? UiColor::FromHex(0x261A10, 0.96f * a) : UiColor::FromHex(0x18110D, 0.94f * a);
            uBd  = undoHov ? UiColor::FromHex(0xFFD07A, 0.96f * a) : UiColor::FromHex(0xC28A4C, 0.80f * a);
            uAcc = undoHov ? UiColor::FromHex(0xFFE2A4, a)         : UiColor::FromHex(0xD8A262, 0.82f * a);
            uTxt = undoHov ? UiColor::FromHex(0xFFF6E4, a)         : UiColor::FromHex(0xF0D8B4, a);
        }

        ui.DrawAngularPanel(rUndoBtn.x, rUndoBtn.y, rUndoBtn.w, rUndoBtn.h, 8.0f * sc, uTop, uBot, uBd, uAcc);
        ui.DrawTextCenterShadowW(rUndoBtn.x + rUndoBtn.w * 0.5f, rUndoBtn.y + (rUndoBtn.h - 16.0f * sc) * 0.46f,
                                 16.0f * sc, undoLabel.c_str(), uTxt, canUndo, true);
    }

    // Bottom-right Confirm Upgrade / Unlock Button
    bool confirmHov = rConfirmBtn.Contains(mx, my);
    float shakeX = (g_denyPulseT > 0.01f) ? (std::sin(g_denyPulseT * 36.0f) * 6.0f * sc * g_denyPulseT) : 0.0f;
    RectF rBtn = {rConfirmBtn.x + shakeX, rConfirmBtn.y, rConfirmBtn.w, rConfirmBtn.h};

    UiColor btnTop, btnBot, btnBd, btnAcc, btnTxt;
    if (actionIsMaxed) {
        btnTop = UiColor::FromHex(0x132824, 0.90f * a);
        btnBot = UiColor::FromHex(0x0B1A18, 0.92f * a);
        btnBd  = UiColor::FromHex(0x4AB88C, 0.72f * a);
        btnAcc = UiColor{0, 0, 0, 0};
        btnTxt = UiColor::FromHex(0x88E8C0, a);
    } else if (!actionCanAfford) {
        btnTop = UiColor::FromHex(0x20131C, 0.88f * a);
        btnBot = UiColor::FromHex(0x140B12, 0.90f * a);
        btnBd  = UiColor::FromHex(0x8A3E4C, 0.72f * a);
        btnAcc = UiColor{0, 0, 0, 0};
        btnTxt = UiColor::FromHex(0xA87A84, a);
    } else {
        bool isDt   = (g_selectedCategory == 3);
        bool isBlue = (g_selectedCategory == kCatBlueHp);
        btnTop = confirmHov
            ? (isDt   ? UiColor::FromHex(0x522696, 0.98f * a)
             : isBlue ? UiColor::FromHex(0x24468C, 0.98f * a)
                      : UiColor::FromHex(0x1C5286, 0.98f * a))
            : (isDt   ? UiColor::FromHex(0x3A1A6C, 0.96f * a)
             : isBlue ? UiColor::FromHex(0x1A3266, 0.96f * a)
                      : UiColor::FromHex(0x143A62, 0.96f * a));
        btnBot = isDt   ? UiColor::FromHex(0x241044, 0.98f * a)
                : isBlue ? UiColor::FromHex(0x101E44, 0.98f * a)
                         : UiColor::FromHex(0x0D2440, 0.98f * a);
        btnBd  = isDt   ? UiColor::FromHex(0xD294FF, 0.98f * a)
                : isBlue ? UiColor::FromHex(0x8EC8FF, 0.98f * a)
                         : UiColor::FromHex(0x6EEBFF, 0.98f * a);
        btnAcc = isDt   ? UiColor::FromHex(0xE8C4FF, a)
                : isBlue ? UiColor::FromHex(0xC4E4FF, a)
                         : UiColor::FromHex(0xA6F6FF, a);
        btnTxt = UiColor::FromHex(0xFFFFFF, a);
    }

    ui.DrawAngularPanel(rBtn.x, rBtn.y, rBtn.w, rBtn.h, 9.0f * sc, btnTop, btnBot, btnBd, btnAcc);
    ui.DrawTextCenterShadowW(rBtn.x + rBtn.w * 0.5f, rBtn.y + (rBtn.h - 19.5f * sc) * 0.45f,
                             19.5f * sc, actionBtnLabel.c_str(), btnTxt, true, false);

    // 7. Crisp Vergil Silver/Ice-Cyan Software Cursor on top of our backdrop
    if (g_mouseValid.load(std::memory_order_acquire)) {
        ui.DrawCursorPointer(mx, my, sc);
    }
}

} // namespace

// =========================================================================
// Public API
// =========================================================================

void BindWindow(HWND hwnd) {
    if (!hwnd) return;
    EnsureCs();
    EnterCriticalSection(&g_cs);
    HWND curHwnd = g_hwnd.load(std::memory_order_acquire);
    WNDPROC curOrig = g_origWndProc.load(std::memory_order_acquire);
    if (curHwnd == hwnd && curOrig != nullptr) {
        LeaveCriticalSection(&g_cs);
        return;
    }
    if (curHwnd && curOrig) {
        if (g_hwndIsUnicode.load(std::memory_order_acquire)) {
            SetWindowLongPtrW(curHwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(curOrig));
        } else {
            SetWindowLongPtrA(curHwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(curOrig));
        }
        g_origWndProc.store(nullptr, std::memory_order_release);
    }
    bool isUni = (IsWindowUnicode(hwnd) != FALSE);
    g_hwndIsUnicode.store(isUni, std::memory_order_release);
    g_hwnd.store(hwnd, std::memory_order_release);
    // Pre-seed g_origWndProc before SetWindowLongPtr so even a concurrent message never hits null orig
    WNDPROC seedProc = reinterpret_cast<WNDPROC>(
        isUni ? GetWindowLongPtrW(hwnd, GWLP_WNDPROC) : GetWindowLongPtrA(hwnd, GWLP_WNDPROC));
    if (seedProc != &Hook_WndProc) {
        g_origWndProc.store(seedProc, std::memory_order_release);
    }
    WNDPROC prevProc = reinterpret_cast<WNDPROC>(
        isUni
            ? SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&Hook_WndProc))
            : SetWindowLongPtrA(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&Hook_WndProc)));
    if (prevProc && prevProc != &Hook_WndProc) {
        g_origWndProc.store(prevProc, std::memory_order_release);
    }
    LeaveCriticalSection(&g_cs);
    LogMsg("YamatoUpgradeUI WndProc hooked on HWND=%p (unicode=%d)", hwnd, isUni ? 1 : 0);
}

void UnbindWindow() {
    g_upgradeUiOpen.store(false, std::memory_order_release);
    g_state.upgradeUiOpen = false;
    g_escBtnVisible.store(false, std::memory_order_release);
    g_escBtnCanOpen.store(false, std::memory_order_release);
    SyncMenuInputBlockMainThread(false);
    if (!g_csReady) return;

    EnterCriticalSection(&g_cs);
    HWND curHwnd = g_hwnd.load(std::memory_order_acquire);
    WNDPROC curOrig = g_origWndProc.load(std::memory_order_acquire);
    if (curHwnd && curOrig) {
        if (IsWindow(curHwnd)) {
            KillTimer(curHwnd, kTimerKeepAliveBlockId);
            KillTimer(curHwnd, kTimerRestoreFailsafeId);
            if (g_hwndIsUnicode.load(std::memory_order_acquire)) {
                SetWindowLongPtrW(curHwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(curOrig));
            } else {
                SetWindowLongPtrA(curHwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(curOrig));
            }
        }
        g_keepAliveTimerOn = false;
        g_restoreDeferCount = 0;
        g_origWndProc.store(nullptr, std::memory_order_release);
        g_hwnd.store(nullptr, std::memory_order_release);
    }
    g_inputQueue.clear();
    LeaveCriticalSection(&g_cs);
}

bool IsOpen() {
    return g_upgradeUiOpen.load(std::memory_order_acquire);
}

void ForceClose() {
    g_upgradeUiOpen.store(false, std::memory_order_release);
    g_state.upgradeUiOpen = false;
    HWND hwnd = g_hwnd.load(std::memory_order_acquire);
    if (hwnd) PostMessageW(hwnd, WM_YAMATO_MENU_SYNC, 1, 0);
}

void UpdateAndRender(Ui2DRenderer& ui,
                     const YfxTextureTable& tex,
                     const RenderFrameSnapshot& snap,
                     float screenW,
                     float screenH,
                     float dtSec) {
    EnsureCs();
    g_animClockSec += std::max(0.0f, std::min(0.10f, dtSec));

    float sw = std::max(1.0f, screenW);
    float sh = std::max(1.0f, screenH);
    g_screenW.store(sw, std::memory_order_release);
    g_screenH.store(sh, std::memory_order_release);

    const bool isEscMain = snap.isEscPauseMainPage || YamatoCombat::IsEscPauseMainPage();
    const bool isAnyMenu = snap.isGameMenuOpen || YamatoCombat::IsGameMenuOpen();
    bool uiOpen = g_upgradeUiOpen.load(std::memory_order_acquire);

    // Safety auto-close: if DL1 exits the pause menu externally, never trap the player
    if (uiOpen && !isAnyMenu) {
        ForceClose();
        uiOpen = false;
    }

    HWND hwnd = g_hwnd.load(std::memory_order_acquire);
    const bool fg = (hwnd != nullptr && GetForegroundWindow() == hwnd);

    // Sample DL1's live orange XUI cursor when on ESC pause menu (before DI8 is unacquired)
    float xuiX = 0.0f, xuiY = 0.0f;
    uint32_t xuiBtns = 0;
    bool hasXuiCursor = false;
    if (!uiOpen && isEscMain) {
        hasXuiCursor = TryReadEngineXuiCursor(sw, sh, xuiX, xuiY, xuiBtns);
    }

    // Unified foreground rising-edge poller (immune to DI8 DISCL_EXCLUSIVE & Chinese IME VK_PROCESSKEY!)
    bool rawLmb = fg && IsPrimaryMouseAsyncDown();
    bool curLmb = uiOpen ? rawLmb : (rawLmb || (fg && ((xuiBtns & 0x1u) != 0)));
    bool curEsc = fg && ((GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0);
    bool curY   = fg && ((GetAsyncKeyState('Y') & 0x8000) != 0);

    bool lmbJustPressed = fg && (curLmb && !g_prevPollLmb);
    bool escJustPressed = fg && (curEsc && !g_prevPollEsc);
    bool yJustPressed   = fg && (curY   && !g_prevPollY);
    g_prevPollLmb = curLmb;
    g_prevPollEsc = curEsc;
    g_prevPollY   = curY;

    if (!fg || !uiOpen) {
        // Keep nav key baselines synced while outside Upgrade UI so held gameplay keys (e.g. W) never misfire on open
        for (int i = 0; i < kNumPolledNavKeys; ++i) {
            g_prevNavKeys[i] = fg && ((GetAsyncKeyState(static_cast<int>(kPolledNavVKs[i])) & 0x8000) != 0);
        }
        g_wasUiOpenPrevFrame = false;
    }

    if (!uiOpen && !isEscMain) {
        g_escBtnVisible.store(false, std::memory_order_release);
        EnterCriticalSection(&g_cs);
        g_inputQueue.clear();
        LeaveCriticalSection(&g_cs);
        return;
    }

    if (uiOpen) {
        g_escBtnVisible.store(false, std::memory_order_release);

        // Fallback ESC close if WndProc hasn't pumped WM_KEYDOWN yet
        if (escJustPressed) {
            if (g_upgradeUiOpen.exchange(false, std::memory_order_acq_rel)) {
                g_state.upgradeUiOpen = false;
                g_swallowNextEscUp.store(true, std::memory_order_release);
                if (hwnd) PostMessageW(hwnd, WM_YAMATO_MENU_SYNC, 0, 0);
                YamatoCombat::PlayUiMoveSfx();
            }
            g_wasUiOpenPrevFrame = false;
            return;
        }

        // Poll Win32 cursor (active once SyncMenuInputBlockMainThread(true) has called IGame::AcquireInput(false))
        SyncCursorFallback();

        std::vector<InputEvt> localEvts;
        float mx = 0.0f, my = 0.0f;
        EnterCriticalSection(&g_cs);
        mx = g_mouseX;
        my = g_mouseY;
        localEvts.swap(g_inputQueue); // Drains WM_MOUSEWHEEL events
        LeaveCriticalSection(&g_cs);

        if (!g_wasUiOpenPrevFrame) {
            g_wasUiOpenPrevFrame = true;
            g_openFadeT = 0.0f;
            g_feedbackTimerSec = 0.0f;
            DisarmResetAll();
            for (int i = 0; i < kNumPolledNavKeys; ++i) {
                g_prevNavKeys[i] = fg && ((GetAsyncKeyState(static_cast<int>(kPolledNavVKs[i])) & 0x8000) != 0);
            }
        } else {
            if (lmbJustPressed) {
                localEvts.push_back({InputEvtKind::LeftClick, 0, mx, my, 0});
            }
            for (int i = 0; i < kNumPolledNavKeys; ++i) {
                bool down = fg && ((GetAsyncKeyState(static_cast<int>(kPolledNavVKs[i])) & 0x8000) != 0);
                if (down && !g_prevNavKeys[i]) {
                    localEvts.push_back({InputEvtKind::KeyDown, kPolledNavVKs[i], mx, my, 0});
                }
                g_prevNavKeys[i] = down;
            }
        }

        RenderFullUpgradeScreen(ui, tex, snap, sw, sh, mx, my, localEvts, dtSec);
    } else if (isEscMain) {
        DisarmResetAll();
        EnterCriticalSection(&g_cs);
        g_inputQueue.clear();
        if (hasXuiCursor) {
            g_mouseX = xuiX;
            g_mouseY = xuiY;
            g_mouseValid.store(true, std::memory_order_release);
        }
        LeaveCriticalSection(&g_cs);

        RenderEscPauseEntry(ui, tex, snap, sw, sh, xuiX, xuiY, hasXuiCursor,
                            lmbJustPressed, yJustPressed, dtSec);
    }
}

} // namespace YamatoUpgradeUI
