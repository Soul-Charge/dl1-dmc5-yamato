#include "config.h"
#include "yamato_addresses.h"
#include "epic_locale.h"
#include "yamato_progression.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <share.h>
#include <string>
#include <vector>

YamatoConfig       g_cfg;
YamatoRuntimeState g_state;
std::atomic<bool>  g_upgradeUiOpen{false};
char               g_gameDir[MAX_PATH] = {};
char               g_modDir[MAX_PATH]  = {};
char               g_iniPath[MAX_PATH] = {};

namespace {

SRWLOCK                  g_logLock      = SRWLOCK_INIT;
CONDITION_VARIABLE       g_logCv        = CONDITION_VARIABLE_INIT;
CONDITION_VARIABLE       g_logFlushedCv = CONDITION_VARIABLE_INIT;
SRWLOCK                  g_logFileLock  = SRWLOCK_INIT;
std::atomic<bool>        g_logReady{false};
std::atomic<bool>        g_logDetaching{false};
char                     g_logPath[MAX_PATH] = {};

std::vector<std::string> g_logQueue;
uint64_t                 g_logDropped     = 0;
uint64_t                 g_logEnqueuedSeq = 0;
uint64_t                 g_logFlushedSeq  = 0;
uint32_t                 g_logPathEpoch   = 0;
bool                     g_logFlushReq    = false;
bool                     g_logStop        = false;
bool                     g_logRunning     = false;
HANDLE                   g_logThread      = nullptr;

constexpr size_t kMaxLogQueueLines = 4096;
constexpr size_t kLogWakeBatchSize = 32;
constexpr DWORD  kLogFlushPeriodMs = 200;

DWORD WINAPI LogWorkerThreadProc(LPVOID) {
    FILE*    fp          = nullptr;
    uint32_t openedEpoch = 0;
    char     curPath[MAX_PATH] = {};
    std::vector<std::string> batch;
    batch.reserve(256);

    for (;;) {
        uint64_t dropped   = 0;
        uint64_t targetSeq = 0;
        uint32_t pathEpoch = 0;
        bool     stopping  = false;

        AcquireSRWLockExclusive(&g_logLock);
        while (!g_logStop && g_logQueue.empty() && g_logDropped == 0 && !g_logFlushReq) {
            SleepConditionVariableSRW(&g_logCv, &g_logLock, kLogFlushPeriodMs, 0);
            if (!g_logQueue.empty() || g_logDropped != 0 || g_logFlushReq || g_logStop) {
                break;
            }
        }
        batch.swap(g_logQueue);
        dropped       = g_logDropped;
        g_logDropped  = 0;
        targetSeq     = g_logEnqueuedSeq;
        pathEpoch     = g_logPathEpoch;
        if (pathEpoch != openedEpoch) {
            std::snprintf(curPath, sizeof(curPath), "%s", g_logPath);
        }
        stopping      = g_logStop;
        g_logFlushReq = false;
        ReleaseSRWLockExclusive(&g_logLock);

        if (!batch.empty() || dropped > 0 || pathEpoch != openedEpoch) {
            AcquireSRWLockExclusive(&g_logFileLock);
            if (pathEpoch != openedEpoch) {
                if (fp) {
                    std::fflush(fp);
                    std::fclose(fp);
                    fp = nullptr;
                }
                if (curPath[0]) {
                    fp = _fsopen(curPath, "a", _SH_DENYNO);
                }
                openedEpoch = pathEpoch;
            } else if (!fp && curPath[0]) {
                fp = _fsopen(curPath, "a", _SH_DENYNO);
            }

            if (fp) {
                for (const std::string& ln : batch) {
                    std::fwrite(ln.data(), 1, ln.size(), fp);
                }
                if (dropped > 0) {
                    std::fprintf(fp, "[WARN] LogMsg async queue dropped %llu lines under burst load\n",
                                 static_cast<unsigned long long>(dropped));
                }
                std::fflush(fp);
            }
            ReleaseSRWLockExclusive(&g_logFileLock);
            batch.clear();
        }

        AcquireSRWLockExclusive(&g_logLock);
        if (targetSeq > g_logFlushedSeq) {
            g_logFlushedSeq = targetSeq;
        }
        WakeAllConditionVariable(&g_logFlushedCv);
        bool done = stopping && g_logQueue.empty() && g_logDropped == 0;
        ReleaseSRWLockExclusive(&g_logLock);

        if (done) break;
    }

    AcquireSRWLockExclusive(&g_logFileLock);
    if (fp) {
        std::fflush(fp);
        std::fclose(fp);
        fp = nullptr;
    }
    ReleaseSRWLockExclusive(&g_logFileLock);
    return 0;
}

// Clamps an INI float into [lo, hi]; non-finite values (NaN/Inf) fall back to defVal.
float ClampFinite(float v, float lo, float hi, float defVal) {
    if (!std::isfinite(v)) return defVal;
    return std::max(lo, std::min(hi, v));
}

float ReadIniFloat(const char* sec, const char* key, float defVal) {
    char defBuf[64] = {};
    char outBuf[64] = {};
    std::snprintf(defBuf, sizeof(defBuf), "%.4f", defVal);
    GetPrivateProfileStringA(sec, key, defBuf, outBuf, sizeof(outBuf), g_iniPath);
    char* endp = nullptr;
    float v = std::strtof(outBuf, &endp);
    return (endp != outBuf) ? v : defVal;
}

int ReadIniInt(const char* sec, const char* key, int defVal) {
    return static_cast<int>(GetPrivateProfileIntA(sec, key, defVal, g_iniPath));
}

// Returns true when the key physically exists in the INI file (even with an empty value).
bool IniKeyExists(const char* sec, const char* key) {
    char outBuf[8] = {};
    DWORD n = GetPrivateProfileStringA(sec, key, nullptr, outBuf, static_cast<DWORD>(sizeof(outBuf)), g_iniPath);
    return (n != 0);
}

void ReadIniString(const char* sec, const char* key, const char* defVal, char* outBuf, size_t outCap) {
    if (!outBuf || outCap == 0) return;
    GetPrivateProfileStringA(sec, key, defVal ? defVal : "", outBuf, static_cast<DWORD>(outCap), g_iniPath);
    outBuf[outCap - 1] = '\0';
}

void WriteIniFloat(const char* sec, const char* key, float val) {
    char buf[64] = {};
    std::snprintf(buf, sizeof(buf), "%.3f", val);
    WritePrivateProfileStringA(sec, key, buf, g_iniPath);
}

void WriteIniInt(const char* sec, const char* key, int val) {
    char buf[32] = {};
    std::snprintf(buf, sizeof(buf), "%d", val);
    WritePrivateProfileStringA(sec, key, buf, g_iniPath);
}

void WriteShrineSection() {
    WriteIniInt("Shrine", "Enabled", g_cfg.shrineEnabled ? 1 : 0);
    WritePrivateProfileStringA("Shrine", "Map", g_cfg.shrineMap, g_iniPath);
    WriteIniFloat("Shrine", "ChairX", g_cfg.shrineChairX);
    WriteIniFloat("Shrine", "ChairY", g_cfg.shrineChairY);
    WriteIniFloat("Shrine", "ChairZ", g_cfg.shrineChairZ);
    WriteIniFloat("Shrine", "ChairYawDeg", g_cfg.shrineChairYawDeg);
    WriteIniFloat("Shrine", "SwordOffX", g_cfg.shrineSwordOffX);
    WriteIniFloat("Shrine", "SwordOffY", g_cfg.shrineSwordOffY);
    WriteIniFloat("Shrine", "SwordOffZ", g_cfg.shrineSwordOffZ);
    WriteIniFloat("Shrine", "SwordTiltX", g_cfg.shrineSwordTiltX);
    WriteIniFloat("Shrine", "SwordTiltY", g_cfg.shrineSwordTiltY);
    WriteIniFloat("Shrine", "SwordTiltZ", g_cfg.shrineSwordTiltZ);
    WriteIniFloat("Shrine", "SwordSpinDeg", g_cfg.shrineSwordSpinDeg);
    WriteIniFloat("Shrine", "InteractRadius", g_cfg.shrineInteractRadius);
    WriteIniInt("Shrine", "InteractKeyVK", g_cfg.shrineInteractKeyVK);
}

void WriteOrbHudAndUiSections() {
    WriteIniFloat("OrbHud", "OffsetX", g_cfg.orbHudOffsetX);
    WriteIniFloat("OrbHud", "OffsetY", g_cfg.orbHudOffsetY);
    WriteIniFloat("OrbHud", "Scale", g_cfg.orbHudScale);
    WriteIniInt("UpgradeUI", "AllowWithoutYamato", g_cfg.upgradeUiAllowWithoutYamato ? 1 : 0);
    WriteIniInt("UpgradeUI", "EscPauseMainScreenId", g_cfg.escPauseMainScreenIdOverride);
    WriteIniInt("Progression", "RedOrbPreset", g_cfg.redOrbPreset);
    WriteIniInt("Progression", "PurpleOrbPreset", g_cfg.purpleOrbPreset);
    WriteIniInt("Progression", "BlueOrbPreset", g_cfg.blueOrbPreset);
    WriteIniInt("Progression", "BalanceRevision", g_cfg.balanceRevision);
}

void WriteJceSection() {
    WriteIniInt("JudgementCutEnd", "HoldKeyVK", g_cfg.jceHoldKeyVK);
    WriteIniFloat("JudgementCutEnd", "PressDelaySec", g_cfg.jcePressDelaySec);
    WriteIniFloat("JudgementCutEnd", "ChargeSec", g_cfg.jceChargeSec);
    WriteIniFloat("JudgementCutEnd", "RequiredDtRunes", g_cfg.jceRequiredDtRunes);
    WriteIniFloat("JudgementCutEnd", "AttackRadius", g_cfg.jceAttackRadius);
    WriteIniFloat("JudgementCutEnd", "FieldRadius", g_cfg.jceFieldRadius);
    WriteIniInt("JudgementCutEnd", "StormHits", g_cfg.jceStormHits);
    WriteIniFloat("JudgementCutEnd", "StormTotalDmgMul", g_cfg.jceStormTotalDmgMul);
    WriteIniFloat("JudgementCutEnd", "FinisherDmgMul", g_cfg.jceFinisherDmgMul);
    WriteIniFloat("JudgementCutEnd", "FinisherForce", g_cfg.jceFinisherForce);
}

void WritePortalSection() {
    WriteIniInt("Portal", "Enabled", g_cfg.portalEnabled ? 1 : 0);
    WriteIniInt("Portal", "KeyVK", g_cfg.portalKeyVK);
    WriteIniFloat("Portal", "HoldSec", g_cfg.portalHoldSec);
    WriteIniFloat("Portal", "OpenDurationSec", g_cfg.portalOpenDurationSec);
    WriteIniFloat("Portal", "Volume", g_cfg.portalVolume);
    WriteIniInt("Portal", "AllowInSafezone", g_cfg.portalAllowInSafezone ? 1 : 0);
}

// Balance migration rev 1 -> rev 2: only untouched legacy defaults are upgraded,
// any value the user edited by hand is preserved.
void MigrateBalanceRev1To2(int fileBalanceRev) {
    int migrated = 0;
    auto migrateIfOld = [&](float& field, const char* sec, const char* key,
                            float oldDef1, float oldDef2, float newDef) {
        if (std::fabs(field - oldDef1) < 1e-3f || std::fabs(field - oldDef2) < 1e-3f) {
            field = newDef;
            WriteIniFloat(sec, key, field);
            ++migrated;
        }
    };
    // Migrate only untouched legacy defaults (v0.2.1 0.90 & v0.2.2 1.00 for ComboA1), preserving user edits
    migrateIfOld(g_cfg.comboA1DamageMul,      "YamatoMoves",  "ComboA1DamageMul",      1.00f, 0.90f, 0.65f);
    migrateIfOld(g_cfg.rapidSlashDamageMul,   "YamatoMoves",  "RapidSlashDamageMul",   1.35f, 1.35f, 1.00f);
    migrateIfOld(g_cfg.jcBaseDamageMul,       "JudgementCut", "NormalDamageMul",       1.10f, 1.10f, 2.00f);
    migrateIfOld(g_cfg.jjc12DamageMul,        "JudgementCut", "Jjc12DamageMul",        3.30f, 3.30f, 5.00f);
    migrateIfOld(g_cfg.jjc3FinisherDamageMul, "JudgementCut", "Jjc3FinisherDamageMul", 3.60f, 3.60f, 5.60f);
    g_cfg.balanceRevision = 2;
    WriteIniInt("Progression", "BalanceRevision", g_cfg.balanceRevision);
    LogMsg("Config balance migration rev %d -> 2: migrated=%d/5 (A1=%.2f Rapid=%.2f JC=%.2f JJC12=%.2f JJC3=%.2f)",
           fileBalanceRev, migrated,
           g_cfg.comboA1DamageMul, g_cfg.rapidSlashDamageMul,
           g_cfg.jcBaseDamageMul, g_cfg.jjc12DamageMul, g_cfg.jjc3FinisherDamageMul);
}

// Balance migration rev 2 -> rev 3: only values still sitting on the Rev-2 defaults are
// upgraded to the Rev-3 defaults. Hand-tuned values keep their number (no rollback of
// mirageNormalCooldownSec / mirageProjectileSpeed / jceAttackRadius / jceFieldRadius /
// jceStormTotalDmgMul / jceFinisherDmgMul / dtGainHitMirage, which are not part of this list).
void MigrateBalanceRev2To3(int fileBalanceRev) {
    int migrated = 0;
    auto migrateRev3 = [&](float& field, const char* sec, const char* key,
                           float oldDef, float newDef) {
        if (std::fabs(field - oldDef) < 1e-4f) {
            field = newDef;
            WriteIniFloat(sec, key, field);
            ++migrated;
        } else if (!IniKeyExists(sec, key)) {
            WriteIniFloat(sec, key, field); // key was absent: persist the effective Rev-3 default
        }
    };
    migrateRev3(g_cfg.dtGainHitSlash,         "DevilTrigger",  "GainHitSlash",         0.08f, 0.12f);
    migrateRev3(g_cfg.jcBaseDamageMul,        "JudgementCut", "NormalDamageMul",       2.00f, 1.50f);
    migrateRev3(g_cfg.jjc12DamageMul,         "JudgementCut", "Jjc12DamageMul",        5.00f, 3.00f);
    migrateRev3(g_cfg.jjc3FinisherDamageMul,  "JudgementCut", "Jjc3FinisherDamageMul", 5.60f, 3.60f);
    migrateRev3(g_cfg.comboA1DamageMul,      "YamatoMoves",  "ComboA1DamageMul",      0.65f, 0.85f);
    migrateRev3(g_cfg.rapidSlashDamageMul,   "YamatoMoves",  "RapidSlashDamageMul",   1.00f, 1.50f);
    migrateRev3(g_cfg.rapidSlashCooldownSec, "YamatoMoves",  "RapidSlashCooldownSec", 1.00f, 1.80f);
    g_cfg.balanceRevision = 3;
    WriteIniInt("Progression", "BalanceRevision", g_cfg.balanceRevision);
    LogMsg("Config balance migration rev %d -> 3: migrated=%d/7 (Slash=%.2f JC=%.2f JJC12=%.2f JJC3=%.2f A1=%.2f Rapid=%.2f RapidCD=%.2f)",
           fileBalanceRev, migrated,
           g_cfg.dtGainHitSlash, g_cfg.jcBaseDamageMul, g_cfg.jjc12DamageMul,
           g_cfg.jjc3FinisherDamageMul, g_cfg.comboA1DamageMul,
           g_cfg.rapidSlashDamageMul, g_cfg.rapidSlashCooldownSec);
}

// DT auto-heal tuning migration (Rev 3 defaults -> current defaults):
// only untouched legacy defaults are upgraded in place, hand-tuned values keep
// their number. Fires once per INI that still carries the Rev-3 trio.
void MigrateDtAutoHealDefaults() {
    if (!IniKeyExists("DevilTrigger", "AutoHealMinReserveDt") ||
        !IniKeyExists("DevilTrigger", "AutoHealDtPerSec") ||
        !IniKeyExists("DevilTrigger", "AutoHealHpFracPerSec")) {
        return; // nothing stored -> keep the compiled-in defaults
    }
    const bool onLegacyDefaults =
        (std::fabs(g_cfg.dtAutoHealMinReserveDt - 1.00f) < 1e-4f) &&
        (std::fabs(g_cfg.dtAutoHealDtPerSec     - 0.25f) < 1e-4f) &&
        (std::fabs(g_cfg.dtAutoHealHpFracPerSec - 0.08f) < 1e-4f);
    if (!onLegacyDefaults) {
        return; // user-tuned -> never overwrite
    }
    g_cfg.dtAutoHealMinReserveDt = 3.00f;
    g_cfg.dtAutoHealDtPerSec     = 0.10f;
    g_cfg.dtAutoHealHpFracPerSec = 0.032f;
    WriteIniFloat("DevilTrigger", "AutoHealMinReserveDt", g_cfg.dtAutoHealMinReserveDt);
    WriteIniFloat("DevilTrigger", "AutoHealDtPerSec",     g_cfg.dtAutoHealDtPerSec);
    WriteIniFloat("DevilTrigger", "AutoHealHpFracPerSec", g_cfg.dtAutoHealHpFracPerSec);
    LogMsg("Config DT auto-heal migration: MinReserveDt 1.00 -> 3.00, DtPerSec 0.25 -> 0.10, HpFracPerSec 0.08 -> 0.032");
}

} // namespace

void LogInit(const char* gameDir) {
    g_logDetaching.store(false, std::memory_order_release);

    std::snprintf(g_gameDir, sizeof(g_gameDir), "%s", gameDir ? gameDir : ".");
    char modsParent[MAX_PATH] = {};
    std::snprintf(modsParent, sizeof(modsParent), "%s\\mods", g_gameDir);
    CreateDirectoryA(modsParent, nullptr);
    std::snprintf(g_modDir, sizeof(g_modDir), "%s\\mods\\DMC5_Yamato", g_gameDir);
    CreateDirectoryA(g_modDir, nullptr);
    std::snprintf(g_iniPath, sizeof(g_iniPath), "%s\\dmc5_yamato.ini", g_gameDir);

    char desiredLogPath[MAX_PATH] = {};
    std::snprintf(desiredLogPath, sizeof(desiredLogPath), "%s\\dmc5_yamato.log", g_modDir);

    AcquireSRWLockExclusive(&g_logFileLock);
    FILE* fp = _fsopen(desiredLogPath, "w", _SH_DENYNO);
    if (fp) {
        SYSTEMTIME st{};
        GetLocalTime(&st);
        std::fprintf(fp, "=== DL1 x DMC5 Yamato & Mirage Blades Native Log (%04d-%02d-%02d %02d:%02d:%02d) ===\n",
                     st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
        std::fflush(fp);
        std::fclose(fp);
    }
    ReleaseSRWLockExclusive(&g_logFileLock);

    AcquireSRWLockExclusive(&g_logLock);
    std::snprintf(g_logPath, sizeof(g_logPath), "%s", desiredLogPath);
    g_logPathEpoch += 1;
    g_logQueue.clear();
    if (g_logQueue.capacity() < 256) {
        g_logQueue.reserve(256);
    }
    g_logDropped  = 0;
    g_logStop     = false;
    g_logFlushReq = true;
    if (!g_logRunning) {
        g_logThread = CreateThread(nullptr, 0, &LogWorkerThreadProc, nullptr, 0, nullptr);
        if (g_logThread) {
            g_logRunning = true;
        }
    } else {
        WakeConditionVariable(&g_logCv);
    }
    ReleaseSRWLockExclusive(&g_logLock);

    g_logReady.store(true, std::memory_order_release);
}

void LogMsg(const char* fmt, ...) {
    if (!fmt || !g_logReady.load(std::memory_order_acquire) ||
        g_logDetaching.load(std::memory_order_acquire)) {
        return;
    }

    SYSTEMTIME st{};
    GetLocalTime(&st);
    char lineBuf[1024];
    int prefixLen = std::snprintf(lineBuf, sizeof(lineBuf) - 2, "[%02d:%02d:%02d.%03d] ",
                                  st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    if (prefixLen < 0) prefixLen = 0;
    if (prefixLen > static_cast<int>(sizeof(lineBuf) - 4)) {
        prefixLen = static_cast<int>(sizeof(lineBuf) - 4);
    }

    va_list ap;
    va_start(ap, fmt);
    int bodyLen = std::vsnprintf(lineBuf + prefixLen,
                                 sizeof(lineBuf) - static_cast<size_t>(prefixLen) - 2,
                                 fmt, ap);
    va_end(ap);

    size_t totalLen = static_cast<size_t>(prefixLen);
    if (bodyLen > 0) {
        size_t maxBody = sizeof(lineBuf) - static_cast<size_t>(prefixLen) - 2;
        totalLen += std::min(static_cast<size_t>(bodyLen), maxBody);
    }
    lineBuf[totalLen++] = '\n';
    lineBuf[totalLen]   = '\0';

    std::string line(lineBuf, totalLen);

    bool wakeNow      = false;
    bool fallbackSync = false;
    char fallbackPath[MAX_PATH] = {};

    AcquireSRWLockExclusive(&g_logLock);
    if (!g_logRunning) {
        fallbackSync = true;
        std::snprintf(fallbackPath, sizeof(fallbackPath), "%s", g_logPath);
    } else {
        if (g_logQueue.size() < kMaxLogQueueLines) {
            g_logQueue.push_back(std::move(line));
        } else {
            g_logDropped += 1;
        }
        g_logEnqueuedSeq += 1;
        wakeNow = (g_logQueue.size() >= kLogWakeBatchSize);
    }
    ReleaseSRWLockExclusive(&g_logLock);

    if (wakeNow) {
        WakeConditionVariable(&g_logCv);
    } else if (fallbackSync && fallbackPath[0]) {
        AcquireSRWLockExclusive(&g_logFileLock);
        FILE* fp = _fsopen(fallbackPath, "a", _SH_DENYNO);
        if (fp) {
            std::fwrite(line.data(), 1, line.size(), fp);
            std::fflush(fp);
            std::fclose(fp);
        }
        ReleaseSRWLockExclusive(&g_logFileLock);
    }
}

void LogFlushPending() {
    if (!g_logReady.load(std::memory_order_acquire) ||
        g_logDetaching.load(std::memory_order_acquire)) {
        return;
    }

    AcquireSRWLockExclusive(&g_logLock);
    if (!g_logRunning) {
        ReleaseSRWLockExclusive(&g_logLock);
        return;
    }
    uint64_t wantSeq = g_logEnqueuedSeq;
    g_logFlushReq = true;
    WakeConditionVariable(&g_logCv);

    ULONGLONG startMs = GetTickCount64();
    while (g_logRunning && g_logFlushedSeq < wantSeq) {
        ULONGLONG elapsed = GetTickCount64() - startMs;
        if (elapsed >= 1000ULL) break;
        SleepConditionVariableSRW(&g_logFlushedCv, &g_logLock, static_cast<DWORD>(1000ULL - elapsed), 0);
    }
    ReleaseSRWLockExclusive(&g_logLock);
}

void LogFlushAndShutdown(bool isProcessDetach) {
    if (!g_logReady.load(std::memory_order_acquire)) return;

    if (isProcessDetach) {
        // OS Loader Lock active (DLL_PROCESS_DETACH with lpvReserved != nullptr):
        // NEVER join worker thread or block on locks potentially held by a kernel-terminated thread!
        g_logDetaching.store(true, std::memory_order_release);
        std::vector<std::string> rem;
        char localPath[MAX_PATH] = {};
        if (TryAcquireSRWLockExclusive(&g_logLock)) {
            rem.swap(g_logQueue);
            std::snprintf(localPath, sizeof(localPath), "%s", g_logPath);
            ReleaseSRWLockExclusive(&g_logLock);
        }
        if (!rem.empty() && localPath[0]) {
            if (TryAcquireSRWLockExclusive(&g_logFileLock)) {
                FILE* fp = _fsopen(localPath, "a", _SH_DENYNO);
                if (fp) {
                    for (const std::string& ln : rem) {
                        std::fwrite(ln.data(), 1, ln.size(), fp);
                    }
                    std::fflush(fp);
                    std::fclose(fp);
                }
                ReleaseSRWLockExclusive(&g_logFileLock);
            }
        }
        return;
    }

    HANDLE h = nullptr;
    AcquireSRWLockExclusive(&g_logLock);
    g_logStop     = true;
    g_logFlushReq = true;
    h             = g_logThread;
    g_logThread   = nullptr;
    g_logRunning  = false;
    WakeAllConditionVariable(&g_logCv);
    ReleaseSRWLockExclusive(&g_logLock);

    if (h) {
        WaitForSingleObject(h, 3000);
        CloseHandle(h);
    }

    // Drain any residual lines if enqueued right as worker exited
    std::vector<std::string> rem;
    char localPath[MAX_PATH] = {};
    AcquireSRWLockExclusive(&g_logLock);
    rem.swap(g_logQueue);
    std::snprintf(localPath, sizeof(localPath), "%s", g_logPath);
    g_logFlushedSeq = g_logEnqueuedSeq;
    ReleaseSRWLockExclusive(&g_logLock);

    if (!rem.empty() && localPath[0]) {
        AcquireSRWLockExclusive(&g_logFileLock);
        FILE* fp = _fsopen(localPath, "a", _SH_DENYNO);
        if (fp) {
            for (const std::string& ln : rem) {
                std::fwrite(ln.data(), 1, ln.size(), fp);
            }
            std::fflush(fp);
            std::fclose(fp);
        }
        ReleaseSRWLockExclusive(&g_logFileLock);
    }
}

namespace {
std::atomic<bool> g_chineseUi{false};
char g_uiLanguage[32] = "Auto";

// Use the game's own Steam API instance. Never initialize or shut down Steam here.
const char* SteamGameLanguage() {
    HMODULE api = GetModuleHandleW(L"steam_api64.dll");
    if (!api) return nullptr;
    auto user = reinterpret_cast<int (*)()>(GetProcAddress(api, "SteamAPI_GetHSteamUser"));
    auto apps = reinterpret_cast<void* (*)()>(GetProcAddress(api, "SteamAPI_SteamApps_v008"));
    auto language = reinterpret_cast<const char* (*)(void*)>(
        GetProcAddress(api, "SteamAPI_ISteamApps_GetCurrentGameLanguage"));
    if (!user || !apps || !language || !user()) return nullptr;
    void* instance = apps();
    return instance ? language(instance) : nullptr;
}
}

bool ShouldUseChineseUi() {
    return g_chineseUi.load(std::memory_order_relaxed);
}

// Called on the render thread. Epic can populate its locale after the first frame.
void RefreshUiLanguage() {
    static bool resolved = false;
    static ULONGLONG retryAt = 0;
    if (resolved || GetTickCount64() < retryAt) return;
    retryAt = GetTickCount64() + 1500;
    bool manual = !_stricmp(g_uiLanguage, "Chinese") || !_stricmp(g_uiLanguage, "English");
    if (!manual && YamatoProfile::active == YamatoProfile::Build::Epic155) {
        const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(L"gamedll_x64_rwdi.dll"));
        char locale[3] = {};
        const auto source = EpicLocale::Read(base ? base + EpicLocale::GameSlot : 0, locale);
        const bool chinese = EpicLocale::Chinese(locale, PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_CHINESE);
        g_chineseUi.store(chinese, std::memory_order_relaxed);
        static auto previous = EpicLocale::Source::Windows;
        static bool logged = false;
        if (!logged || source != previous || source == EpicLocale::Source::Game) {
            LogMsg("[UI] Language=%s game=%s source=%s", chinese ? "Chinese" : "English",
                   *locale ? locale : "pending", EpicLocale::Name(source));
            previous = source;
            logged = true;
        }
        resolved = source == EpicLocale::Source::Game;
        return;
    }
    const char* game = manual ? nullptr : SteamGameLanguage();
    if (!manual && (!game || !*game)) return;
    g_chineseUi.store(UseChineseFor(g_uiLanguage, game), std::memory_order_relaxed);
    resolved = true;
    LogMsg("[UI] Language=%s game=%s", ShouldUseChineseUi() ? "Chinese" : "English",
           manual ? "manual" : game);
}

void LoadConfig() {
    if (!g_iniPath[0]) return;
    DWORD attr = GetFileAttributesA(g_iniPath);
    bool exists = (attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY));

    ReadIniString("UI", "Language", "", g_uiLanguage, sizeof(g_uiLanguage));
    if (!*g_uiLanguage) {
        std::strcpy(g_uiLanguage, "Auto");
        WritePrivateProfileStringA("UI", "Language", "Auto", g_iniPath);
    }
    g_chineseUi.store(UseChineseFor(g_uiLanguage, nullptr));
    g_cfg.enableOverlay         = ReadIniInt("UI", "EnableOverlay", 1) != 0;
    g_cfg.showDtBar             = ReadIniInt("UI", "ShowDtBar", 1) != 0;
    g_cfg.showLockOnReticle     = ReadIniInt("UI", "ShowLockOnReticle", 1) != 0;
    g_cfg.reticleBlueTheme      = ReadIniInt("UI", "ReticleBlueTheme", 0) != 0;
    g_cfg.enableTuningMenu      = ReadIniInt("UI", "EnableTuningMenu", 0) != 0;
    g_cfg.menuHotkeyVK          = ReadIniInt("Controls", "MenuHotkeyVK", VK_F9);
    g_cfg.lockOnKeyVK           = ReadIniInt("Controls", "LockOnKeyVK", VK_LSHIFT);
    g_cfg.switchTargetKeyVK     = ReadIniInt("Controls", "SwitchTargetKeyVK", VK_MBUTTON);
    g_cfg.switchTargetAltKeyVK  = ReadIniInt("Controls", "SwitchTargetAltKeyVK", VK_MENU);

    g_cfg.masterSfxVolume       = ReadIniFloat("Audio", "MasterSfxVolume", 0.85f);
    g_cfg.enableOrbDropSfx      = ReadIniInt("Audio", "EnableOrbDropSfx", 1) != 0;

    bool hasOrbHudSec = (ReadIniFloat("OrbHud", "Scale", -1.0f) > 0.0f);

    // dtMaxRunes is driven authoritatively by YamatoProgression::LoadProgression() below (3..10, default 3).
    g_cfg.dtMaxRunes            = 3;
    g_cfg.dtInitialRunes        = ReadIniFloat("DevilTrigger", "InitialRunes", 3.0f);
    g_cfg.dtGainHitSlash        = ReadIniFloat("DevilTrigger", "GainHitSlash", 0.12f);
    g_cfg.dtGainHitMirage       = hasOrbHudSec
        ? ReadIniFloat("DevilTrigger", "GainHitMirage", 0.0f)
        : 0.0f; // One-time migration from legacy v0.2.1 (0.04 -> 0.0 per locked spec)
    g_cfg.dtGainPerfectJjc      = ReadIniFloat("DevilTrigger", "GainPerfectJJC", 0.35f);
    g_cfg.dtGainNotoShort       = ReadIniFloat("DevilTrigger", "GainNotoShort", 0.50f);
    g_cfg.dtGainNotoFull        = ReadIniFloat("DevilTrigger", "GainNotoFull", 1.20f);
    g_cfg.dtGainNotoSkill       = ReadIniFloat("DevilTrigger", "GainNotoSkill", 0.85f);

    // [DevilTrigger] Rev 3 auto-heal (DT -> HP exchange with a hard DT reserve floor)
    g_cfg.dtAutoHealEnable       = ReadIniInt("DevilTrigger", "AutoHealEnable", 1) != 0;
    g_cfg.dtAutoHealHpThreshold  = ClampFinite(ReadIniFloat("DevilTrigger", "AutoHealHpThreshold", 0.80f),
                                               0.10f, 1.00f, 0.80f);
    g_cfg.dtAutoHealMinReserveDt = ClampFinite(ReadIniFloat("DevilTrigger", "AutoHealMinReserveDt", 3.00f),
                                               0.0f, 10.0f, 3.00f);
    g_cfg.dtAutoHealDtPerSec     = ClampFinite(ReadIniFloat("DevilTrigger", "AutoHealDtPerSec", 0.10f),
                                               0.01f, 5.0f, 0.10f);
    g_cfg.dtAutoHealHpFracPerSec = ClampFinite(ReadIniFloat("DevilTrigger", "AutoHealHpFracPerSec", 0.032f),
                                               0.005f, 1.0f, 0.032f);

    g_cfg.jcChargeThresholdMs   = ReadIniFloat("JudgementCut", "ChargeThresholdMs", 500.0f);
    g_cfg.jjcMaxChain           = ReadIniInt("JudgementCut", "JjcMaxChain", 3);
    g_cfg.jcBaseDamageMul       = ReadIniFloat("JudgementCut", "NormalDamageMul", 1.50f);
    g_cfg.jjc12DamageMul        = ReadIniFloat("JudgementCut", "Jjc12DamageMul", 3.00f);
    g_cfg.jjc3FinisherDamageMul = ReadIniFloat("JudgementCut", "Jjc3FinisherDamageMul", 3.60f);
    g_cfg.jcNormalRadius        = ReadIniFloat("JudgementCut", "NormalRadius", 2.5f);
    g_cfg.jjc12Radius           = ReadIniFloat("JudgementCut", "Jjc12Radius", 3.0f);
    g_cfg.jjc3Radius            = ReadIniFloat("JudgementCut", "Jjc3Radius", 3.3f);
    g_cfg.jjcFinisherForce      = ReadIniFloat("JudgementCut", "JjcFinisherForce", 195.0f);

    g_cfg.jceHoldKeyVK          = ReadIniInt("JudgementCutEnd", "HoldKeyVK", 0x5A);
    g_cfg.jcePressDelaySec      = std::max(0.05f, std::min(0.60f, ReadIniFloat("JudgementCutEnd", "PressDelaySec", 0.22f)));
    g_cfg.jceChargeSec          = std::max(0.8f, std::min(3.0f, ReadIniFloat("JudgementCutEnd", "ChargeSec", 1.80f)));
    g_cfg.jceRequiredDtRunes    = std::max(1.0f, std::min(10.0f, ReadIniFloat("JudgementCutEnd", "RequiredDtRunes", 10.0f)));
    // JCE radii: AttackRadius = real hit/freeze range (30m); FieldRadius = barrier/dome visual radius (40m).
    g_cfg.jceAttackRadius       = std::max(5.0f, std::min(50.0f, ReadIniFloat("JudgementCutEnd", "AttackRadius", 30.0f)));
    g_cfg.jceFieldRadius        = std::max(10.0f, std::min(60.0f, ReadIniFloat("JudgementCutEnd", "FieldRadius", 40.0f)));
    g_cfg.jceStormHits          = std::max(1, std::min(16, ReadIniInt("JudgementCutEnd", "StormHits", 8)));
    g_cfg.jceStormTotalDmgMul   = std::max(0.5f, ReadIniFloat("JudgementCutEnd", "StormTotalDmgMul", 12.0f));
    g_cfg.jceFinisherDmgMul     = std::max(1.0f, ReadIniFloat("JudgementCutEnd", "FinisherDmgMul", 20.0f));
    g_cfg.jceFinisherForce      = std::max(50.0f, ReadIniFloat("JudgementCutEnd", "FinisherForce", 260.0f));

    // [Portal] Spatial Portal ("其他" category skill, unlocked for 500,000 Red Orbs)
    g_cfg.portalEnabled         = ReadIniInt("Portal", "Enabled", 1) != 0;
    g_cfg.portalKeyVK           = std::max(1, std::min(255, ReadIniInt("Portal", "KeyVK", 0x58)));
    g_cfg.portalHoldSec         = ClampFinite(ReadIniFloat("Portal", "HoldSec", 1.5f), 0.5f, 30.0f, 1.5f);
    g_cfg.portalOpenDurationSec = ClampFinite(ReadIniFloat("Portal", "OpenDurationSec", 15.0f), 1.0f, 300.0f, 15.0f);
    g_cfg.portalVolume          = ClampFinite(ReadIniFloat("Portal", "Volume", 1.0f), 0.0f, 1.0f, 1.0f);
    g_cfg.portalAllowInSafezone = ReadIniInt("Portal", "AllowInSafezone", 1) != 0;

    g_cfg.comboA1DamageMul      = ReadIniFloat("YamatoMoves", "ComboA1DamageMul", 0.85f);
    // Legacy removed-move fields silently accepted for backwards INI compatibility
    g_cfg.comboA2DamageMul      = ReadIniFloat("YamatoMoves", "ComboA2DamageMul", 1.05f);
    g_cfg.comboA3DamageMul      = ReadIniFloat("YamatoMoves", "ComboA3DamageMul", 1.65f);
    g_cfg.rapidSlashDamageMul   = ReadIniFloat("YamatoMoves", "RapidSlashDamageMul", 1.50f);
    g_cfg.rapidSlashDashDist    = ReadIniFloat("YamatoMoves", "RapidSlashDashDist", 15.0f);
    const float fileRapidCd     = ReadIniFloat("YamatoMoves", "RapidSlashCooldownSec", -1.0f);
    g_cfg.rapidSlashCooldownSec = std::max(0.0f, std::min(10.0f, (fileRapidCd >= 0.0f) ? fileRapidCd : 1.80f));
    const int   fileRapidRev    = ReadIniInt("YamatoMoves", "RapidSlashRevision", 0);
    g_cfg.upperSlashDamageMul   = ReadIniFloat("YamatoMoves", "UpperSlashDamageMul", 1.30f);
    g_cfg.voidSlashDamageMul    = ReadIniFloat("YamatoMoves", "VoidSlashDamageMul", 1.40f);
    g_cfg.voidSlashSlowSec      = ReadIniFloat("YamatoMoves", "VoidSlashSlowSec", 3.2f);
    g_cfg.aerialCleaveDamageMul = ReadIniFloat("YamatoMoves", "AerialCleaveDamageMul", 1.55f);

    g_cfg.lockOnMaxRange        = ReadIniFloat("LockOn", "MaxRange", 25.0f);
    g_cfg.lockOnBreakRange      = ReadIniFloat("LockOn", "BreakRange", 28.0f);

    // Legacy fields silently accepted for backwards INI compatibility (no effect on combat damage)
    g_cfg.mirageFixedDamage        = ReadIniFloat("MirageBlades", "FixedDamage", 360.0f);
    g_cfg.mirageScaleWithResonance = ReadIniInt("MirageBlades", "ScaleWithResonance", 0) != 0;
    g_cfg.mirageNormalCooldownSec  = std::max(0.05f, std::min(1.0f, ReadIniFloat("MirageBlades", "NormalCooldownSec", 0.12f)));
    g_cfg.mirageWallStickSec       = ReadIniFloat("MirageBlades", "WallStickSec", 2.0f);
    g_cfg.mirageEnemyStickSec      = ReadIniFloat("MirageBlades", "EnemyStickSec", 3.5f);
    g_cfg.mirageProjectileSpeed    = ReadIniFloat("MirageBlades", "ProjectileSpeed", 46.0f);
    g_cfg.mirageHoldThresholdMs    = ReadIniFloat("MirageBlades", "HoldThresholdMs", 320.0f);
    g_cfg.spiralRadius             = ReadIniFloat("MirageBlades", "SpiralRadius", 1.42f);
    g_cfg.spiralDurationSec        = ReadIniFloat("MirageBlades", "SpiralDurationSec", 9.0f);
    g_cfg.spiralHitsPerBlade       = ReadIniInt("MirageBlades", "SpiralHitsPerBlade", 3);
    g_cfg.stormRingRadius          = ReadIniFloat("MirageBlades", "StormRingRadius", 1.90f);
    g_cfg.stormHoverSec            = ReadIniFloat("MirageBlades", "StormHoverSec", 0.52f);
    g_cfg.stormLaunchForce         = ReadIniFloat("MirageBlades", "StormLaunchForce", 220.0f);
    g_cfg.heavyRainHeight          = ReadIniFloat("MirageBlades", "HeavyRainHeight", 5.5f);
    g_cfg.heavyRainRadius          = ReadIniFloat("MirageBlades", "HeavyRainRadius", 2.8f);
    g_cfg.heavyRainPinSec          = ReadIniFloat("MirageBlades", "HeavyRainPinSec", 2.8f);

    // Legacy deprecated field silently accepted (never applied to combat damage)
    g_cfg.yamatoResonanceDmg       = ReadIniFloat("Resonance", "YamatoResonanceDmg", 0.0f);

    g_cfg.orbHudOffsetX            = ReadIniFloat("OrbHud", "OffsetX", 0.0f);
    g_cfg.orbHudOffsetY            = ReadIniFloat("OrbHud", "OffsetY", 0.0f);
    g_cfg.orbHudScale              = std::max(0.4f, std::min(2.5f, ReadIniFloat("OrbHud", "Scale", 1.0f)));
    g_cfg.upgradeUiAllowWithoutYamato  = ReadIniInt("UpgradeUI", "AllowWithoutYamato", 0) != 0;
    g_cfg.escPauseMainScreenIdOverride = ReadIniInt("UpgradeUI", "EscPauseMainScreenId", -1);
    g_cfg.redOrbPreset                 = std::max(0, std::min(2, ReadIniInt("Progression", "RedOrbPreset", 1)));
    g_cfg.purpleOrbPreset              = std::max(0, std::min(2, ReadIniInt("Progression", "PurpleOrbPreset", 1)));
    g_cfg.blueOrbPreset                = std::max(0, std::min(2, ReadIniInt("Progression", "BlueOrbPreset", 1)));
    const int fileBalanceRev           = ReadIniInt("Progression", "BalanceRevision", 1);
    // Rev 3 schema. An older file still loads its stored (user) values; the migration
    // helpers below upgrade untouched legacy defaults in place.
    g_cfg.balanceRevision              = (exists && fileBalanceRev >= 3) ? fileBalanceRev : 3;

    ReloadShrineConfig();

    int dbgPreset = ReadIniInt("Debug", "EnableTestPresetPlayback", -1);
    if (dbgPreset < 0) dbgPreset = ReadIniInt("UI", "EnableTestPresetPlayback", 0);
    g_cfg.enableTestPresetPlayback = (dbgPreset != 0);

    g_state.dtCurrentRunes = std::max(0.0f, g_cfg.dtInitialRunes);

    // Load independent progression file (authoritatively syncs dtMaxRunes, purpleOrbPreset & clamps dtCurrentRunes)
    YamatoProgression::LoadProgression();

    bool hasUiSec = (ReadIniInt("UI", "EnableOverlay", -1) >= 0);
    if (!exists || !hasUiSec) {
        // Partial / missing INI: upgrade an old balance revision before writing defaults.
        if (exists && fileBalanceRev < 2) MigrateBalanceRev1To2(fileBalanceRev);
        if (exists && fileBalanceRev < 3) MigrateBalanceRev2To3(fileBalanceRev);
        SaveConfig();
    } else {
        // One-shot balance migrations: rev 1 -> 2 first, then rev 2 -> 3 on top of it.
        if (fileBalanceRev < 2) MigrateBalanceRev1To2(fileBalanceRev);
        if (fileBalanceRev < 3) MigrateBalanceRev2To3(fileBalanceRev);
        // Back-fill the Rev-3 [DevilTrigger] auto-heal keys and [Progression] BlueOrbPreset
        // for INI files created before they existed (never overwrites an existing key).
        if (!IniKeyExists("DevilTrigger", "AutoHealEnable")) {
            WriteIniInt("DevilTrigger", "AutoHealEnable", g_cfg.dtAutoHealEnable ? 1 : 0);
            WriteIniFloat("DevilTrigger", "AutoHealHpThreshold", g_cfg.dtAutoHealHpThreshold);
            WriteIniFloat("DevilTrigger", "AutoHealMinReserveDt", g_cfg.dtAutoHealMinReserveDt);
            WriteIniFloat("DevilTrigger", "AutoHealDtPerSec", g_cfg.dtAutoHealDtPerSec);
            WriteIniFloat("DevilTrigger", "AutoHealHpFracPerSec", g_cfg.dtAutoHealHpFracPerSec);
        }
        if (!IniKeyExists("Progression", "RedOrbPreset")) {
            WriteIniInt("Progression", "RedOrbPreset", g_cfg.redOrbPreset);
        }
        if (!IniKeyExists("Progression", "BlueOrbPreset")) {
            WriteIniInt("Progression", "BlueOrbPreset", g_cfg.blueOrbPreset);
        }
        if (ReadIniInt("Shrine", "Enabled", -1) < 0) {
            WriteShrineSection();
        }
        if (ReadIniInt("JudgementCutEnd", "HoldKeyVK", -1) < 0) {
            WriteJceSection();
        } else if (ReadIniFloat("JudgementCutEnd", "PressDelaySec", -1.0f) < 0.0f) {
            WriteIniFloat("JudgementCutEnd", "PressDelaySec", g_cfg.jcePressDelaySec);
        }
        if (ReadIniInt("Portal", "Enabled", -1) < 0) {
            WritePortalSection(); // Back-fill the new [Portal] section for pre-existing INI files
        }
        if (fileRapidCd < 0.0f) {
            WriteIniFloat("YamatoMoves", "RapidSlashCooldownSec", g_cfg.rapidSlashCooldownSec);
        }
        if (fileRapidRev < 2) {
            // Migrate legacy pre-multiplier RapidSlashDashDist (6.8 -> 12.2m, 13.6 -> 24.5m)
            // to direct meters (default 15.0m); custom non-default values convert by *1.80 once.
            const float oldDist = g_cfg.rapidSlashDashDist;
            if (std::fabs(oldDist - 6.8f) < 0.05f || std::fabs(oldDist - 13.6f) < 0.05f) {
                g_cfg.rapidSlashDashDist = 15.0f;
            } else {
                g_cfg.rapidSlashDashDist = std::max(6.0f, std::min(32.0f, oldDist * 1.80f));
            }
            WriteIniFloat("YamatoMoves", "RapidSlashDashDist", g_cfg.rapidSlashDashDist);
            WriteIniInt("YamatoMoves", "RapidSlashRevision", 2);
            LogMsg("Config RapidSlash migration rev %d -> 2: DashDist %.2f -> %.2fm CooldownSec=%.2f",
                   fileRapidRev, oldDist, g_cfg.rapidSlashDashDist, g_cfg.rapidSlashCooldownSec);
        }
        if (!hasOrbHudSec) {
            WriteIniInt("DevilTrigger", "MaxRunes", g_cfg.dtMaxRunes);
            WriteIniFloat("DevilTrigger", "GainHitMirage", g_cfg.dtGainHitMirage);
            WriteIniFloat("MirageBlades", "NormalCooldownSec", g_cfg.mirageNormalCooldownSec);
            WriteIniInt("Audio", "EnableOrbDropSfx", g_cfg.enableOrbDropSfx ? 1 : 0);
            WriteOrbHudAndUiSections();
        }
    }

    // Smooth-migrate the untouched Rev-3 DT auto-heal trio to the current tuning
    // (only fires when the INI still carries the legacy defaults; user edits are kept).
    MigrateDtAutoHealDefaults();
}

void ReloadShrineConfig() {
    if (!g_iniPath[0]) return;
    g_cfg.shrineEnabled        = ReadIniInt("Shrine", "Enabled", 1) != 0;
    ReadIniString("Shrine", "Map", "slums_interior", g_cfg.shrineMap, sizeof(g_cfg.shrineMap));
    g_cfg.shrineChairX         = ReadIniFloat("Shrine", "ChairX", 260.525f);
    g_cfg.shrineChairY         = ReadIniFloat("Shrine", "ChairY", 250.884f);
    g_cfg.shrineChairZ         = ReadIniFloat("Shrine", "ChairZ", 79.206f);
    g_cfg.shrineChairYawDeg    = ReadIniFloat("Shrine", "ChairYawDeg", 0.57f);
    g_cfg.shrineSwordOffX      = ReadIniFloat("Shrine", "SwordOffX", 0.50f);
    g_cfg.shrineSwordOffY      = ReadIniFloat("Shrine", "SwordOffY", 0.00f);
    g_cfg.shrineSwordOffZ      = ReadIniFloat("Shrine", "SwordOffZ", 0.14f);
    g_cfg.shrineSwordTiltX     = ReadIniFloat("Shrine", "SwordTiltX", -0.19f);
    g_cfg.shrineSwordTiltY     = ReadIniFloat("Shrine", "SwordTiltY", 0.96f);
    g_cfg.shrineSwordTiltZ     = ReadIniFloat("Shrine", "SwordTiltZ", -0.20f);
    g_cfg.shrineSwordSpinDeg   = ReadIniFloat("Shrine", "SwordSpinDeg", 20.0f);
    g_cfg.shrineInteractRadius = ReadIniFloat("Shrine", "InteractRadius", 2.60f);
    g_cfg.shrineInteractKeyVK  = ReadIniInt("Shrine", "InteractKeyVK", 0x46);
    if (g_cfg.shrineInteractRadius < 0.8f) g_cfg.shrineInteractRadius = 0.8f;
    if (g_cfg.shrineInteractRadius > 8.0f) g_cfg.shrineInteractRadius = 8.0f;
}

void SaveConfig() {
    if (!g_iniPath[0]) return;
    WriteIniInt("UI", "EnableOverlay", g_cfg.enableOverlay ? 1 : 0);
    WriteIniInt("UI", "ShowDtBar", g_cfg.showDtBar ? 1 : 0);
    WriteIniInt("UI", "ShowLockOnReticle", g_cfg.showLockOnReticle ? 1 : 0);
    WriteIniInt("UI", "ReticleBlueTheme", g_cfg.reticleBlueTheme ? 1 : 0);
    WriteIniInt("UI", "EnableTuningMenu", g_cfg.enableTuningMenu ? 1 : 0);

    WriteIniInt("Controls", "MenuHotkeyVK", g_cfg.menuHotkeyVK);
    WriteIniInt("Controls", "LockOnKeyVK", g_cfg.lockOnKeyVK);
    WriteIniInt("Controls", "SwitchTargetKeyVK", g_cfg.switchTargetKeyVK);
    WriteIniInt("Controls", "SwitchTargetAltKeyVK", g_cfg.switchTargetAltKeyVK);

    WriteIniFloat("Audio", "MasterSfxVolume", g_cfg.masterSfxVolume);
    WriteIniInt("Audio", "EnableOrbDropSfx", g_cfg.enableOrbDropSfx ? 1 : 0);

    WriteIniInt("DevilTrigger", "MaxRunes", g_cfg.dtMaxRunes);
    WriteIniFloat("DevilTrigger", "InitialRunes", g_cfg.dtInitialRunes);
    WriteIniFloat("DevilTrigger", "GainHitSlash", g_cfg.dtGainHitSlash);
    WriteIniFloat("DevilTrigger", "GainHitMirage", g_cfg.dtGainHitMirage);
    WriteIniFloat("DevilTrigger", "GainPerfectJJC", g_cfg.dtGainPerfectJjc);
    WriteIniFloat("DevilTrigger", "GainNotoShort", g_cfg.dtGainNotoShort);
    WriteIniFloat("DevilTrigger", "GainNotoFull", g_cfg.dtGainNotoFull);
    WriteIniFloat("DevilTrigger", "GainNotoSkill", g_cfg.dtGainNotoSkill);
    WriteIniInt("DevilTrigger", "AutoHealEnable", g_cfg.dtAutoHealEnable ? 1 : 0);
    WriteIniFloat("DevilTrigger", "AutoHealHpThreshold", g_cfg.dtAutoHealHpThreshold);
    WriteIniFloat("DevilTrigger", "AutoHealMinReserveDt", g_cfg.dtAutoHealMinReserveDt);
    WriteIniFloat("DevilTrigger", "AutoHealDtPerSec", g_cfg.dtAutoHealDtPerSec);
    WriteIniFloat("DevilTrigger", "AutoHealHpFracPerSec", g_cfg.dtAutoHealHpFracPerSec);

    WriteIniFloat("JudgementCut", "ChargeThresholdMs", g_cfg.jcChargeThresholdMs);
    WriteIniInt("JudgementCut", "JjcMaxChain", g_cfg.jjcMaxChain);
    WriteIniFloat("JudgementCut", "NormalDamageMul", g_cfg.jcBaseDamageMul);
    WriteIniFloat("JudgementCut", "Jjc12DamageMul", g_cfg.jjc12DamageMul);
    WriteIniFloat("JudgementCut", "Jjc3FinisherDamageMul", g_cfg.jjc3FinisherDamageMul);
    WriteIniFloat("JudgementCut", "NormalRadius", g_cfg.jcNormalRadius);
    WriteIniFloat("JudgementCut", "Jjc12Radius", g_cfg.jjc12Radius);
    WriteIniFloat("JudgementCut", "Jjc3Radius", g_cfg.jjc3Radius);
    WriteIniFloat("JudgementCut", "JjcFinisherForce", g_cfg.jjcFinisherForce);

    WriteJceSection();
    WritePortalSection();

    WriteIniFloat("YamatoMoves", "ComboA1DamageMul", g_cfg.comboA1DamageMul);
    WriteIniFloat("YamatoMoves", "RapidSlashDamageMul", g_cfg.rapidSlashDamageMul);
    WriteIniFloat("YamatoMoves", "RapidSlashDashDist", g_cfg.rapidSlashDashDist);
    WriteIniFloat("YamatoMoves", "RapidSlashCooldownSec", g_cfg.rapidSlashCooldownSec);
    WriteIniInt("YamatoMoves", "RapidSlashRevision", 2);

    WriteIniFloat("LockOn", "MaxRange", g_cfg.lockOnMaxRange);
    WriteIniFloat("LockOn", "BreakRange", g_cfg.lockOnBreakRange);

    WriteIniFloat("MirageBlades", "NormalCooldownSec", g_cfg.mirageNormalCooldownSec);
    WriteIniFloat("MirageBlades", "WallStickSec", g_cfg.mirageWallStickSec);
    WriteIniFloat("MirageBlades", "EnemyStickSec", g_cfg.mirageEnemyStickSec);
    WriteIniFloat("MirageBlades", "ProjectileSpeed", g_cfg.mirageProjectileSpeed);
    WriteIniFloat("MirageBlades", "HoldThresholdMs", g_cfg.mirageHoldThresholdMs);
    WriteIniFloat("MirageBlades", "SpiralRadius", g_cfg.spiralRadius);
    WriteIniFloat("MirageBlades", "SpiralDurationSec", g_cfg.spiralDurationSec);
    WriteIniInt("MirageBlades", "SpiralHitsPerBlade", g_cfg.spiralHitsPerBlade);
    WriteIniFloat("MirageBlades", "StormRingRadius", g_cfg.stormRingRadius);
    WriteIniFloat("MirageBlades", "StormHoverSec", g_cfg.stormHoverSec);
    WriteIniFloat("MirageBlades", "StormLaunchForce", g_cfg.stormLaunchForce);
    WriteIniFloat("MirageBlades", "HeavyRainHeight", g_cfg.heavyRainHeight);
    WriteIniFloat("MirageBlades", "HeavyRainRadius", g_cfg.heavyRainRadius);
    WriteIniFloat("MirageBlades", "HeavyRainPinSec", g_cfg.heavyRainPinSec);

    WriteOrbHudAndUiSections();
    WriteShrineSection();
    WriteIniInt("Debug", "EnableTestPresetPlayback", g_cfg.enableTestPresetPlayback ? 1 : 0);
}

void SetStatusToast(const char* msg, ULONGLONG durMs) {
    if (!msg) return;
    std::snprintf(g_state.statusMsg, sizeof(g_state.statusMsg), "%s", msg);
    g_state.statusMsgUntilMs = GetTickCount64() + durMs;
}
