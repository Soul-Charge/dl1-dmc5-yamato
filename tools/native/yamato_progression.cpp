#include "yamato_progression.h"
#include "config.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace YamatoProgression {

namespace {

SRWLOCK g_progLock     = SRWLOCK_INIT;
SRWLOCK g_saveFileLock = SRWLOCK_INIT;

struct ProgInternalState {
    int64_t  redOrbs                        = 0;
    int32_t  purpleOrbs                     = 0;
    int32_t  yamatoDamageLevel              = 1;
    int32_t  mirageDamageLevel              = 1;
    uint32_t unlockedSkillsMask             = 0;
    int32_t  dtMaxRunes                     = kMinDtRunes;
    int32_t  purpleOrbPreset                = 1;
    int32_t  dtTierPaidCost[kDtExpandTiers] = {};
    int64_t  lastExternalCmdSeq             = 0;
    uint64_t mutationGen                    = 0;
    bool     loaded                         = false;
};

ProgInternalState g_prog{};
OrbHudEventState  g_orbHud{};
// Save-slot scoped storage:
//   g_savesDirPath  = <gameDir>\mods\DMC5_Yamato\saves
//   g_activeSaveKey = normalized save key of the currently bound slot ("" when unbound)
//   g_progPath      = <saves>\<g_activeSaveKey>.ini  ("" while unbound -> write protected)
char              g_progPath[MAX_PATH]   = {};
char              g_extCmdPath[MAX_PATH] = {};
char              g_savesDirPath[MAX_PATH] = {};
char              g_activeSaveKey[128]   = {};
std::atomic<bool> g_activeSaveBound{false};

// Global floor for yamato_orb_cmd.ini Seq (prevents an old command file from being
// replayed into a freshly bound save slot).
std::atomic<int64_t> g_extCmdSeqFloor{0};

// Async coalescing background writer state (ZERO disk I/O on game/Present threads!)
SRWLOCK                g_writerWakeLock = SRWLOCK_INIT;
CONDITION_VARIABLE     g_writerCv       = CONDITION_VARIABLE_INIT;
HANDLE                 g_writerThread   = nullptr;
std::atomic<bool>      g_progDetaching{false};
std::atomic<bool>      g_dirsEnsured{false};
std::atomic<uint64_t>  g_savedGenAtomic{0};
uint64_t               g_dirtyGen       = 0;
uint64_t               g_savedGen       = 0;
ULONGLONG              g_firstDirtyMs   = 0;
ULONGLONG              g_lastDirtyMs    = 0;
bool                   g_urgentFlush    = false;
bool                   g_dirtyIniPreset = false;
int32_t                g_pendingIniPreset = 1;
bool                   g_writerStop     = false;
bool                   g_writerRunning  = false;

constexpr ULONGLONG kKillSaveDebounceMs = 1000ULL; // 1.0s debounce after last kill
constexpr ULONGLONG kKillSaveMaxWaitMs  = 3000ULL; // 3.0s max cap during nonstop combat

std::atomic<ULONGLONG> g_lastExtCmdPollMs{0};
std::atomic<bool>      g_inExtCmdPoll{false};
DWORD                  g_lastCmdWriteHi = 0;
DWORD                  g_lastCmdWriteLo = 0;
DWORD                  g_lastCmdSizeLow = 0;

// Lock-free mirrors for combat hot paths (Hook_ItemDesc_GetDamage, Mirage hit/cast checks)
std::atomic<int32_t>  g_fastBodyLv{1};
std::atomic<int32_t>  g_fastMirageLv{1};
std::atomic<uint32_t> g_fastSkillMask{0};
std::atomic<int32_t>  g_fastDtMaxRunes{kMinDtRunes};

inline int32_t ClampInt(int32_t v, int32_t lo, int32_t hi) {
    return std::max(lo, std::min(hi, v));
}

// Counts ONLY the Mirage Blade family bits (0..3). The Spatial Portal (bit 4) is a
// separate "其他" category entry and is deliberately NOT counted here.
int32_t CountMirageSkillBits(uint32_t mask) {
    int32_t n = 0;
    for (int i = 0; i < kMirageSkillCount; ++i) {
        if ((mask & (1u << i)) != 0u) ++n;
    }
    return n;
}

void SyncFastMirrorsLocked() {
    g_fastBodyLv.store(g_prog.yamatoDamageLevel, std::memory_order_release);
    g_fastMirageLv.store(g_prog.mirageDamageLevel, std::memory_order_release);
    g_fastSkillMask.store(g_prog.unlockedSkillsMask, std::memory_order_release);
    g_fastDtMaxRunes.store(g_prog.dtMaxRunes, std::memory_order_release);
}

void EnsureProgressionPathLocked() {
    char desiredSaves[MAX_PATH] = {};
    char desiredCmd[MAX_PATH]  = {};
    if (g_modDir[0]) {
        char modsParent[MAX_PATH] = {};
        if (g_gameDir[0]) {
            std::snprintf(modsParent, sizeof(modsParent), "%s\\mods", g_gameDir);
            CreateDirectoryA(modsParent, nullptr);
        }
        CreateDirectoryA(g_modDir, nullptr);
        std::snprintf(desiredSaves, sizeof(desiredSaves), "%s\\saves", g_modDir);
        std::snprintf(desiredCmd,   sizeof(desiredCmd),   "%s\\yamato_orb_cmd.ini", g_modDir);
    } else {
        std::snprintf(desiredSaves, sizeof(desiredSaves), ".\\mods\\DMC5_Yamato\\saves");
        std::snprintf(desiredCmd,   sizeof(desiredCmd),   ".\\mods\\DMC5_Yamato\\yamato_orb_cmd.ini");
    }

    if (std::strcmp(g_savesDirPath, desiredSaves) != 0) {
        std::snprintf(g_savesDirPath, sizeof(g_savesDirPath), "%s", desiredSaves);
        CreateDirectoryA(g_savesDirPath, nullptr);
        g_dirsEnsured.store(false, std::memory_order_release);
    }
    if (std::strcmp(g_extCmdPath, desiredCmd) != 0) {
        std::snprintf(g_extCmdPath, sizeof(g_extCmdPath), "%s", desiredCmd);
        g_lastCmdWriteHi = 0;
        g_lastCmdWriteLo = 0;
        g_lastCmdSizeLow = 0;
    }

    // Active progression file path is derived from the bound save key only.
    // Unbound -> empty path -> every write path is write-protected.
    char desiredProg[MAX_PATH] = {};
    if (g_activeSaveKey[0] && g_savesDirPath[0]) {
        std::snprintf(desiredProg, sizeof(desiredProg), "%s\\%s.ini", g_savesDirPath, g_activeSaveKey);
    }
    if (std::strcmp(g_progPath, desiredProg) != 0) {
        std::snprintf(g_progPath, sizeof(g_progPath), "%s", desiredProg);
    }
}

int64_t ComputeTotalSpentRedLocked() {
    int64_t total = 0;
    for (int lv = 2; lv <= g_prog.yamatoDamageLevel && lv <= kMaxDamageLevel; ++lv) {
        total += kBodyCost[lv - 1];
    }
    for (int lv = 2; lv <= g_prog.mirageDamageLevel && lv <= kMaxDamageLevel; ++lv) {
        total += kMirageCost[lv - 1];
    }
    for (int i = 0; i < kMirageSkillCount; ++i) {
        if ((g_prog.unlockedSkillsMask & (1u << i)) != 0u) {
            total += kSkillUnlockCost[i];
        }
    }
    // Spatial Portal ("其他" category) — 500,000 Red Orbs, refunded exactly like any other purchase
    if ((g_prog.unlockedSkillsMask & kSkillBitPortal) != 0u) {
        total += kPortalUnlockCost;
    }
    return total;
}

int32_t ComputeTotalSpentPurpleLocked() {
    int64_t total = 0;
    int bought = ClampInt(g_prog.dtMaxRunes - kMinDtRunes, 0, kDtExpandTiers);
    for (int i = 0; i < bought; ++i) {
        total += std::max<int32_t>(0, g_prog.dtTierPaidCost[i]);
    }
    return (total > 2147483647LL) ? 2147483647 : static_cast<int32_t>(total);
}

ProgressionSnapshot BuildSnapshotLocked() {
    ProgressionSnapshot s{};
    s.redOrbs            = g_prog.redOrbs;
    s.purpleOrbs         = g_prog.purpleOrbs;
    s.yamatoDamageLevel  = g_prog.yamatoDamageLevel;
    s.mirageDamageLevel  = g_prog.mirageDamageLevel;
    s.unlockedSkillsMask = g_prog.unlockedSkillsMask;
    s.dtMaxRunes         = g_prog.dtMaxRunes;
    s.purpleOrbPreset    = g_prog.purpleOrbPreset;
    for (int i = 0; i < kDtExpandTiers; ++i) {
        s.dtTierPaidCost[i] = g_prog.dtTierPaidCost[i];
    }

    s.currentBodyDamage   = GetBodyDamageForLevel(s.yamatoDamageLevel);
    s.nextBodyDamage      = GetBodyDamageForLevel(std::min(kMaxDamageLevel, s.yamatoDamageLevel + 1));
    s.nextBodyCost        = GetBodyUpgradeCostForNextLevel(s.yamatoDamageLevel);

    s.currentMirageDamage = GetMirageDamageForLevel(s.mirageDamageLevel);
    s.nextMirageDamage    = GetMirageDamageForLevel(std::min(kMaxDamageLevel, s.mirageDamageLevel + 1));
    s.nextMirageCost      = GetMirageUpgradeCostForNextLevel(s.mirageDamageLevel);

    s.nextDtExpandCost    = GetDtExpandCostForNextRune(s.dtMaxRunes, s.purpleOrbPreset);
    s.unlockedSkillCount  = CountMirageSkillBits(s.unlockedSkillsMask);
    s.portalUnlocked      = ((s.unlockedSkillsMask & kSkillBitPortal) != 0u);
    s.lastPortalRefundCost = s.portalUnlocked ? kPortalUnlockCost : 0;

    s.totalSpentRedOrbs    = ComputeTotalSpentRedLocked();
    s.totalSpentPurpleOrbs = ComputeTotalSpentPurpleLocked();
    s.lastBodyRefundCost   = (s.yamatoDamageLevel > 1) ? kBodyCost[s.yamatoDamageLevel - 1] : 0;
    s.lastMirageRefundCost = (s.mirageDamageLevel > 1) ? kMirageCost[s.mirageDamageLevel - 1] : 0;
    s.lastDtRefundCost     = (s.dtMaxRunes > kMinDtRunes) ? g_prog.dtTierPaidCost[s.dtMaxRunes - kMinDtRunes - 1] : 0;
    s.hasAnyUpgrade        = (s.yamatoDamageLevel > 1) || (s.mirageDamageLevel > 1) ||
                             (s.unlockedSkillsMask != 0u) || (s.dtMaxRunes > kMinDtRunes);
    s.lastExternalCmdSeq   = g_prog.lastExternalCmdSeq;
    return s;
}

void RecordOrbDeltaLocked(int64_t redDelta, int32_t purpleDelta, bool isSpend, bool fromUpgradeUi) {
    if (redDelta == 0 && purpleDelta == 0) return;

    g_orbHud.changeSeq += 1;
    // Strictly advance gainSeq & gameplay gain totals ONLY on gameplay orb gains (never on Upgrade UI refunds/spends!)
    if (!fromUpgradeUi && !isSpend && (redDelta > 0 || purpleDelta > 0)) {
        g_orbHud.gainSeq += 1;
        if (redDelta > 0)    g_orbHud.totalRedGained    += redDelta;
        if (purpleDelta > 0) g_orbHud.totalPurpleGained += static_cast<int64_t>(purpleDelta);
    }
    if (fromUpgradeUi) {
        if (redDelta < 0)    g_orbHud.totalRedSpent    += (-redDelta);
        if (redDelta > 0)    g_orbHud.totalRedSpent     = std::max<int64_t>(0, g_orbHud.totalRedSpent - redDelta);
        if (purpleDelta < 0) g_orbHud.totalPurpleSpent += static_cast<int64_t>(-purpleDelta);
        if (purpleDelta > 0) g_orbHud.totalPurpleSpent  = std::max<int64_t>(0, g_orbHud.totalPurpleSpent - static_cast<int64_t>(purpleDelta));
    } else {
        if (redDelta < 0)    g_orbHud.totalRedSpent    += (-redDelta);
        if (purpleDelta < 0) g_orbHud.totalPurpleSpent += static_cast<int64_t>(-purpleDelta);
    }

    g_orbHud.currentRedOrbs    = g_prog.redOrbs;
    g_orbHud.currentPurpleOrbs = g_prog.purpleOrbs;
    g_orbHud.lastRedDelta      = redDelta;
    g_orbHud.lastPurpleDelta   = purpleDelta;
    g_orbHud.redChanged        = (redDelta != 0);
    g_orbHud.purpleChanged     = (purpleDelta != 0);
    g_orbHud.lastWasSpend      = isSpend;
    g_orbHud.lastFromUpgradeUi = fromUpgradeUi;
    g_orbHud.lastChangeTickMs  = GetTickCount64();
}

int64_t ReadIniInt64(const char* path, const char* sec, const char* key, int64_t defVal) {
    char defBuf[64] = {};
    char outBuf[64] = {};
    std::snprintf(defBuf, sizeof(defBuf), "%lld", static_cast<long long>(defVal));
    GetPrivateProfileStringA(sec, key, defBuf, outBuf, sizeof(outBuf), path);
    char* endp = nullptr;
    long long v = std::strtoll(outBuf, &endp, 10);
    return (endp != outBuf) ? static_cast<int64_t>(v) : defVal;
}

int32_t ReadIniInt32(const char* path, const char* sec, const char* key, int32_t defVal) {
    int64_t v = ReadIniInt64(path, sec, key, static_cast<int64_t>(defVal));
    if (v < -2147483647LL) return -2147483647;
    if (v >  2147483647LL) return  2147483647;
    return static_cast<int32_t>(v);
}

int FormatProgressionIniContent(const ProgressionSnapshot& snap, char* content, size_t cap) {
    return std::snprintf(
        content, cap,
        "; DL1 x DMC5 Yamato Independent Progression Data (Atomic Persist)\r\n"
        "[Progression]\r\n"
        "RedOrbs=%lld\r\n"
        "PurpleOrbs=%d\r\n"
        "YamatoDamageLevel=%d\r\n"
        "MirageDamageLevel=%d\r\n"
        "UnlockedSkillsMask=%u\r\n"
        "DtMaxRunes=%d\r\n"
        "PurpleOrbPreset=%d\r\n"
        "DtTierPaid0=%d\r\n"
        "DtTierPaid1=%d\r\n"
        "DtTierPaid2=%d\r\n"
        "DtTierPaid3=%d\r\n"
        "DtTierPaid4=%d\r\n"
        "DtTierPaid5=%d\r\n"
        "DtTierPaid6=%d\r\n"
        "LastExternalCmdSeq=%lld\r\n",
        static_cast<long long>(snap.redOrbs),
        static_cast<int>(snap.purpleOrbs),
        static_cast<int>(snap.yamatoDamageLevel),
        static_cast<int>(snap.mirageDamageLevel),
        static_cast<unsigned>(snap.unlockedSkillsMask),
        static_cast<int>(snap.dtMaxRunes),
        static_cast<int>(snap.purpleOrbPreset),
        static_cast<int>(snap.dtTierPaidCost[0]),
        static_cast<int>(snap.dtTierPaidCost[1]),
        static_cast<int>(snap.dtTierPaidCost[2]),
        static_cast<int>(snap.dtTierPaidCost[3]),
        static_cast<int>(snap.dtTierPaidCost[4]),
        static_cast<int>(snap.dtTierPaidCost[5]),
        static_cast<int>(snap.dtTierPaidCost[6]),
        static_cast<long long>(snap.lastExternalCmdSeq));
}

bool WriteSnapshotToDiskRaw(const ProgressionSnapshot& snap, const char* dstPath, bool logOnError) {
    if (!dstPath || !dstPath[0]) return false;

    if (!g_dirsEnsured.load(std::memory_order_acquire)) {
        if (g_gameDir[0]) {
            char modsParent[MAX_PATH] = {};
            std::snprintf(modsParent, sizeof(modsParent), "%s\\mods", g_gameDir);
            CreateDirectoryA(modsParent, nullptr);
        }
        if (g_modDir[0]) {
            CreateDirectoryA(g_modDir, nullptr);
        }
        if (g_savesDirPath[0]) {
            CreateDirectoryA(g_savesDirPath, nullptr);
        }
        g_dirsEnsured.store(true, std::memory_order_release);
    }

    char tmpPath[MAX_PATH] = {};
    std::snprintf(tmpPath, sizeof(tmpPath), "%s.tmp", dstPath);

    char content[1280] = {};
    int len = FormatProgressionIniContent(snap, content, sizeof(content));

    bool ok = false;
    if (len > 0 && len < static_cast<int>(sizeof(content))) {
        HANDLE hFile = CreateFileA(
            tmpPath,
            GENERIC_WRITE,
            0,
            nullptr,
            CREATE_ALWAYS,
            FILE_ATTRIBUTE_NORMAL,
            nullptr);
        if (hFile == INVALID_HANDLE_VALUE && g_modDir[0]) {
            CreateDirectoryA(g_modDir, nullptr);
            hFile = CreateFileA(tmpPath, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        }
        if (hFile != INVALID_HANDLE_VALUE) {
            DWORD written = 0;
            BOOL wOk = WriteFile(hFile, content, static_cast<DWORD>(len), &written, nullptr);
            if (wOk && written == static_cast<DWORD>(len)) {
                FlushFileBuffers(hFile);
                ok = true;
            }
            CloseHandle(hFile);
        }
    }

    if (ok) {
        // Crash-atomic rename WITHOUT MOVEFILE_WRITE_THROUGH (avoids NTFS metadata sync stalls while tmp was already flushed)
        if (!MoveFileExA(tmpPath, dstPath, MOVEFILE_REPLACE_EXISTING)) {
            DWORD err = GetLastError();
            if (logOnError) {
                LogMsg("Progression atomic rename FAILED (err=%lu): %s -> %s",
                       static_cast<unsigned long>(err), tmpPath, dstPath);
            }
            ok = false;
        }
    } else if (logOnError) {
        LogMsg("Progression temp write FAILED: %s (err=%lu)",
               tmpPath, static_cast<unsigned long>(GetLastError()));
    }
    return ok;
}

// =========================================================================
// Save-Slot State Helpers
// =========================================================================

// Resets the in-memory progression to the documented fresh-save defaults
// (Lv.1 body / Lv.1 mirage / 0 skills / 3 DT runes / 0 red / 0 purple).
void ResetProgressionStateLocked(bool keepPreset) {
    const int32_t keep = keepPreset ? g_prog.purpleOrbPreset : 1;
    g_prog.redOrbs            = 0;
    g_prog.purpleOrbs         = 0;
    g_prog.yamatoDamageLevel  = 1;
    g_prog.mirageDamageLevel  = 1;
    g_prog.unlockedSkillsMask = 0;
    g_prog.dtMaxRunes         = kMinDtRunes;
    g_prog.purpleOrbPreset    = ClampInt(keep, 0, kDtPresetCount - 1);
    g_prog.lastExternalCmdSeq = 0;
    for (int i = 0; i < kDtExpandTiers; ++i) {
        g_prog.dtTierPaidCost[i] = 0;
    }
}

// Clears the transient floating-text fields of the Orb HUD event state.
// Monotonic counters (changeSeq / gainSeq / cumulative totals) are intentionally kept.
void ResetOrbHudTransientLocked() {
    g_orbHud = OrbHudEventState{};
    g_orbHud.currentRedOrbs    = 0;
    g_orbHud.currentPurpleOrbs = 0;
    g_orbHud.lastRedDelta      = 0;
    g_orbHud.lastPurpleDelta   = 0;
    g_orbHud.redChanged        = false;
    g_orbHud.purpleChanged     = false;
    g_orbHud.lastWasSpend      = false;
    g_orbHud.lastFromUpgradeUi = false;
    g_orbHud.lastChangeTickMs  = 0;
}

// Reads the installer-owned PurpleOrbPreset from the global dmc5_yamato.ini.
// `fallback` is returned when the global ini does not define a valid preset
// (use -1 to detect "not configured").
int32_t ReadConfiguredPurpleOrbPreset(int32_t fallback) {
    if (!g_iniPath[0]) return fallback;
    DWORD attr = GetFileAttributesA(g_iniPath);
    if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_DIRECTORY)) return fallback;
    int cfgPreset = static_cast<int>(GetPrivateProfileIntA("Progression", "PurpleOrbPreset", -1, g_iniPath));
    if (cfgPreset < 0 || cfgPreset >= kDtPresetCount) {
        cfgPreset = static_cast<int>(GetPrivateProfileIntA("DevilTrigger", "PurpleOrbPreset", -1, g_iniPath));
    }
    if (cfgPreset >= 0 && cfgPreset < kDtPresetCount) return cfgPreset;
    return fallback;
}

// Loads ONE save-slot ini file into g_prog (caller holds g_progLock exclusively).
// Returns true when the file existed. `outNeedPersist` reports a required rewrite.
bool LoadProgressionFileLocked(const char* path, bool* outNeedPersist) {
    if (outNeedPersist) *outNeedPersist = false;
    if (!path || !path[0]) return false;

    DWORD attr = GetFileAttributesA(path);
    const bool exists = (attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY));
    if (!exists) return false;

    bool needPersist = false;

    int64_t  red    = ReadIniInt64(path, "Progression", "RedOrbs", 0);
    int32_t  purple = ReadIniInt32(path, "Progression", "PurpleOrbs", 0);
    int32_t  bodyLv = ReadIniInt32(path, "Progression", "YamatoDamageLevel", 1);
    int32_t  mirLv  = ReadIniInt32(path, "Progression", "MirageDamageLevel", 1);
    int32_t  mask   = ReadIniInt32(path, "Progression", "UnlockedSkillsMask", 0);
    int32_t  dtMax  = ReadIniInt32(path, "Progression", "DtMaxRunes", kMinDtRunes);
    int32_t  preset = ReadIniInt32(path, "Progression", "PurpleOrbPreset", g_prog.purpleOrbPreset);
    int64_t  extSeq = ReadIniInt64(path, "Progression", "LastExternalCmdSeq", 0);

    g_prog.redOrbs            = std::max<int64_t>(0, red);
    g_prog.purpleOrbs         = std::max<int32_t>(0, purple);
    g_prog.yamatoDamageLevel  = ClampInt(bodyLv, 1, kMaxDamageLevel);
    g_prog.mirageDamageLevel  = ClampInt(mirLv, 1, kMaxDamageLevel);
    g_prog.unlockedSkillsMask = static_cast<uint32_t>(mask) & kSkillMaskAll;
    g_prog.dtMaxRunes         = ClampInt(dtMax, kMinDtRunes, kMaxDtRunes);
    g_prog.lastExternalCmdSeq = std::max<int64_t>(0, extSeq);
    // A command already consumed in another save slot must never be replayed here.
    g_prog.lastExternalCmdSeq = std::max<int64_t>(g_prog.lastExternalCmdSeq,
                                                 g_extCmdSeqFloor.load(std::memory_order_acquire));
    int32_t clampedPreset     = ClampInt(preset, 0, kDtPresetCount - 1);

    // Zero-exploit per-tier paid Purple Orb loading + safe legacy migration
    const int boughtTiers = g_prog.dtMaxRunes - kMinDtRunes;
    for (int i = 0; i < kDtExpandTiers; ++i) {
        char keyName[24] = {};
        std::snprintf(keyName, sizeof(keyName), "DtTierPaid%d", i);
        int32_t paid = ReadIniInt32(path, "Progression", keyName, -1);
        if (i < boughtTiers) {
            if (paid <= 0 || paid > 10000) {
                // Legacy file missing DtTierPaid* -> migrate using the file's recorded preset
                g_prog.dtTierPaidCost[i] = kDtExpandCost[clampedPreset][i];
                needPersist = true;
            } else {
                g_prog.dtTierPaidCost[i] = paid;
            }
        } else {
            if (paid > 0) needPersist = true;
            g_prog.dtTierPaidCost[i] = 0;
        }
    }

    // PurpleOrbPreset is owned by the installer (dmc5_yamato.ini): always honor it when
    // explicitly defined, while never shrinking DtMaxRunes nor altering dtTierPaidCost.
    const int32_t cfgPreset = ReadConfiguredPurpleOrbPreset(-1);
    if (cfgPreset >= 0 && cfgPreset < kDtPresetCount && cfgPreset != clampedPreset) {
        clampedPreset = cfgPreset;
        needPersist = true;
    }
    g_prog.purpleOrbPreset = clampedPreset;

    if (outNeedPersist) *outNeedPersist = needPersist;
    return true;
}

// Serializes slot switches with any synchronous flush in progress. The writer
// thread never holds this lock across disk I/O and uses immutable path snapshots.
SRWLOCK g_slotSwitchLock = SRWLOCK_INIT;

// Flush the bound slot. Caller MUST hold g_slotSwitchLock. The path is captured
// while g_progLock is held and paired with the snapshot captured under that lock.
bool FlushActiveSlotToDiskLocked(bool requireDirty) {
    char path[MAX_PATH] = {};
    uint64_t gen = 0;
    ProgressionSnapshot snap{};
    bool haveSnapshot = false;
    AcquireSRWLockExclusive(&g_progLock);
    std::snprintf(path, sizeof(path), "%s", g_progPath);
    gen = g_prog.mutationGen;
    if (path[0] && (!requireDirty || gen > g_savedGenAtomic.load(std::memory_order_acquire))) {
        snap = BuildSnapshotLocked();
        haveSnapshot = true;
    }
    ReleaseSRWLockExclusive(&g_progLock);
    if (!haveSnapshot) return false;

    AcquireSRWLockExclusive(&g_saveFileLock);
    const bool ok = WriteSnapshotToDiskRaw(snap, path, true);
    ReleaseSRWLockExclusive(&g_saveFileLock);

    if (ok) {
        AcquireSRWLockExclusive(&g_writerWakeLock);
        if (gen > g_savedGen) {
            g_savedGen = gen;
            g_savedGenAtomic.store(gen, std::memory_order_release);
            if (g_dirtyGen > g_savedGen) {
                g_firstDirtyMs = g_lastDirtyMs;
            } else {
                g_urgentFlush = false;
            }
        }
        ReleaseSRWLockExclusive(&g_writerWakeLock);
    }
    return ok;
}

bool WriteProgressionFileAtomicImpl() {
    // Never wait behind an in-progress slot switch from the background thread.
    if (!TryAcquireSRWLockExclusive(&g_slotSwitchLock)) return false;
    // Strict lock ordering: g_saveFileLock -> g_progLock (shared, <0.5us), released BEFORE disk I/O!
    AcquireSRWLockExclusive(&g_saveFileLock);

    ProgressionSnapshot snap{};
    uint64_t snapGen = 0;
    char dstPath[MAX_PATH] = {};
    // Path AND snapshot are captured inside the SAME critical section, so a concurrent
    // save-slot switch can never pair old data with the new slot path (or vice versa).
    AcquireSRWLockShared(&g_progLock);
    snap    = BuildSnapshotLocked();
    snapGen = g_prog.mutationGen;
    std::snprintf(dstPath, sizeof(dstPath), "%s", g_progPath);
    ReleaseSRWLockShared(&g_progLock);

    if (!dstPath[0]) {
        // The path may only be missing because the base directories were not resolved yet.
        // Re-resolve once; if it is still empty, no save slot is bound -> write protected.
        AcquireSRWLockExclusive(&g_progLock);
        EnsureProgressionPathLocked();
        std::snprintf(dstPath, sizeof(dstPath), "%s", g_progPath);
        if (dstPath[0]) {
            snap    = BuildSnapshotLocked();
            snapGen = g_prog.mutationGen;
        }
        ReleaseSRWLockExclusive(&g_progLock);
        if (!dstPath[0]) {
            ReleaseSRWLockExclusive(&g_saveFileLock);
            ReleaseSRWLockExclusive(&g_slotSwitchLock);
            return false; // No active save slot -> nothing is persisted.
        }
    }

    bool ok = WriteSnapshotToDiskRaw(snap, dstPath, true);
    ReleaseSRWLockExclusive(&g_saveFileLock);
    ReleaseSRWLockExclusive(&g_slotSwitchLock);

    if (ok) {
        AcquireSRWLockExclusive(&g_writerWakeLock);
        if (snapGen > g_savedGen) {
            g_savedGen = snapGen;
            g_savedGenAtomic.store(snapGen, std::memory_order_release);
            if (g_dirtyGen > g_savedGen) {
                // New mutations arrived mid-write -> start fresh coalesce window from last dirty timestamp
                g_firstDirtyMs = g_lastDirtyMs;
            } else {
                g_urgentFlush = false;
            }
        }
        ReleaseSRWLockExclusive(&g_writerWakeLock);
    }
    return ok;
}

DWORD WINAPI ProgressionWriterThreadProc(LPVOID) {
    for (;;) {
        bool    doIniPreset = false;
        int32_t iniPreset   = 1;

        AcquireSRWLockExclusive(&g_writerWakeLock);
        for (;;) {
            if (g_writerStop) break;
            if (g_dirtyGen <= g_savedGen && !g_dirtyIniPreset) {
                SleepConditionVariableSRW(&g_writerCv, &g_writerWakeLock, INFINITE, 0);
                continue;
            }
            if (g_urgentFlush || g_dirtyIniPreset) {
                break; // Immediate 0ms flush for Upgrade UI / external orb cmd / explicit flush!
            }
            ULONGLONG nowMs      = GetTickCount64();
            ULONGLONG sinceLast  = (nowMs >= g_lastDirtyMs)  ? (nowMs - g_lastDirtyMs)  : 0ULL;
            ULONGLONG sinceFirst = (nowMs >= g_firstDirtyMs) ? (nowMs - g_firstDirtyMs) : 0ULL;
            if (sinceLast >= kKillSaveDebounceMs || sinceFirst >= kKillSaveMaxWaitMs) {
                break; // Debounce or max-wait window elapsed -> coalesce write now!
            }
            ULONGLONG remDebounce = kKillSaveDebounceMs - sinceLast;
            ULONGLONG remMaxWait  = kKillSaveMaxWaitMs  - sinceFirst;
            DWORD sleepMs = static_cast<DWORD>(std::max<ULONGLONG>(1ULL, std::min(remDebounce, remMaxWait)));
            SleepConditionVariableSRW(&g_writerCv, &g_writerWakeLock, sleepMs, 0);
        }

        if (g_writerStop && g_dirtyGen <= g_savedGen && !g_dirtyIniPreset) {
            ReleaseSRWLockExclusive(&g_writerWakeLock);
            break;
        }

        doIniPreset      = g_dirtyIniPreset;
        iniPreset        = g_pendingIniPreset;
        g_dirtyIniPreset = false;
        g_urgentFlush    = false;
        ReleaseSRWLockExclusive(&g_writerWakeLock);

        if (doIniPreset && g_iniPath[0]) {
            char pBuf[16] = {};
            std::snprintf(pBuf, sizeof(pBuf), "%d", static_cast<int>(iniPreset));
            WritePrivateProfileStringA("Progression", "PurpleOrbPreset", pBuf, g_iniPath);
        }

        // No save slot bound -> nothing to persist. Clear the dirty marker instead of
        // retrying forever (would otherwise hot-loop the writer thread while unbound).
        bool haveSlot = false;
        {
            AcquireSRWLockShared(&g_progLock);
            haveSlot = (g_progPath[0] != '\0');
            ReleaseSRWLockShared(&g_progLock);
        }
        if (!haveSlot) {
            AcquireSRWLockExclusive(&g_writerWakeLock);
            if (g_dirtyGen > g_savedGen) {
                g_savedGen = g_dirtyGen;
                g_savedGenAtomic.store(g_dirtyGen, std::memory_order_release);
            }
            ReleaseSRWLockExclusive(&g_writerWakeLock);
            continue;
        }

        if (!WriteProgressionFileAtomicImpl()) {
            // Brief backoff before retry if file was transiently locked by AV/indexer
            AcquireSRWLockExclusive(&g_writerWakeLock);
            if (!g_writerStop) {
                SleepConditionVariableSRW(&g_writerCv, &g_writerWakeLock, 150, 0);
            }
            ReleaseSRWLockExclusive(&g_writerWakeLock);
        }
    }
    return 0;
}

void EnsureWriterThreadStartedLocked() {
    if (!g_writerRunning && !g_progDetaching.load(std::memory_order_acquire)) {
        g_writerStop   = false;
        g_writerThread = CreateThread(nullptr, 0, &ProgressionWriterThreadProc, nullptr, 0, nullptr);
        if (g_writerThread) {
            g_writerRunning = true;
        }
    }
}

void ScheduleProgressionSave(uint64_t mutGen, bool urgent, bool syncIniPreset = false, int32_t iniPresetVal = 1) {
    if (g_progDetaching.load(std::memory_order_acquire)) return;

    // Write protection: while no save slot is bound, nothing may reach the disk.
    // The global dmc5_yamato.ini PurpleOrbPreset is the only global setting and stays writable.
    if (!g_activeSaveBound.load(std::memory_order_acquire)) {
        if (syncIniPreset && g_iniPath[0]) {
            char pBuf[16] = {};
            std::snprintf(pBuf, sizeof(pBuf), "%d", static_cast<int>(iniPresetVal));
            WritePrivateProfileStringA("Progression", "PurpleOrbPreset", pBuf, g_iniPath);
        }
        return;
    }

    ULONGLONG nowMs = GetTickCount64();
    bool hasWorker  = false;

    AcquireSRWLockExclusive(&g_writerWakeLock);
    if (g_dirtyGen <= g_savedGen) {
        g_firstDirtyMs = nowMs;
    }
    if (mutGen > g_dirtyGen) {
        g_dirtyGen = mutGen;
    }
    g_lastDirtyMs = nowMs;
    if (urgent) {
        g_urgentFlush = true;
    }
    if (syncIniPreset) {
        g_dirtyIniPreset   = true;
        g_pendingIniPreset = iniPresetVal;
    }
    EnsureWriterThreadStartedLocked();
    hasWorker = g_writerRunning;
    if (hasWorker) {
        WakeConditionVariable(&g_writerCv);
    }
    ReleaseSRWLockExclusive(&g_writerWakeLock);

    if (!hasWorker) {
        if (syncIniPreset && g_iniPath[0]) {
            char pBuf[16] = {};
            std::snprintf(pBuf, sizeof(pBuf), "%d", static_cast<int>(iniPresetVal));
            WritePrivateProfileStringA("Progression", "PurpleOrbPreset", pBuf, g_iniPath);
        }
        WriteProgressionFileAtomicImpl();
    }
}

void SyncDtCapToRuntime(int32_t newMaxRunes, bool grantExpandedRune) {
    int clamped = ClampInt(newMaxRunes, kMinDtRunes, kMaxDtRunes);
    g_cfg.dtMaxRunes = clamped;
    float maxF = static_cast<float>(clamped);
    if (grantExpandedRune) {
        g_state.dtCurrentRunes = std::min(maxF, g_state.dtCurrentRunes + 1.0f);
        g_state.dtFlashTimer   = 0.65f;
    } else {
        g_state.dtCurrentRunes = std::max(0.0f, std::min(maxF, g_state.dtCurrentRunes));
    }
}

struct ExternalOrbCmd {
    int64_t seq         = 0;
    bool    isSetAction = false;
    bool    validAction = false;
    bool    applyRed    = true;
    bool    applyPurple = true;
    int64_t redVal      = 0;
    int64_t purpleVal   = 0;
    bool    applyDt     = false;
    bool    dtFillMax   = false;
    float   dtRunesVal  = 0.0f;
};

char* TrimAsciiInPlace(char* s) {
    while (*s && std::isspace(static_cast<unsigned char>(*s))) ++s;
    size_t len = std::strlen(s);
    while (len > 0 && std::isspace(static_cast<unsigned char>(s[len - 1]))) {
        s[--len] = '\0';
    }
    return s;
}

bool ParseExternalOrbCmdFile(const char* path, ExternalOrbCmd& outCmd) {
    outCmd = ExternalOrbCmd{};
    HANDLE hFile = CreateFileA(
        path,
        GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return false;

    char buf[4096] = {};
    DWORD bytesRead = 0;
    BOOL rOk = ReadFile(hFile, buf, static_cast<DWORD>(sizeof(buf) - 1), &bytesRead, nullptr);
    CloseHandle(hFile);
    if (!rOk || bytesRead == 0) return false;
    buf[bytesRead] = '\0';

    char* cur = buf;
    // Strip optional UTF-8 BOM (EF BB BF) so [OrbCmd] header always parses cleanly
    if (bytesRead >= 3 &&
        static_cast<unsigned char>(cur[0]) == 0xEF &&
        static_cast<unsigned char>(cur[1]) == 0xBB &&
        static_cast<unsigned char>(cur[2]) == 0xBF) {
        cur += 3;
    }

    bool inOrbCmdSec = false;
    while (*cur) {
        char* lineEnd = cur;
        while (*lineEnd && *lineEnd != '\n' && *lineEnd != '\r') ++lineEnd;
        char saved = *lineEnd;
        *lineEnd = '\0';

        char* line = TrimAsciiInPlace(cur);
        if (line[0] != '\0' && line[0] != ';' && line[0] != '#') {
            if (line[0] == '[') {
                char* closeBr = std::strchr(line, ']');
                if (closeBr) {
                    *closeBr = '\0';
                    char* secName = TrimAsciiInPlace(line + 1);
                    inOrbCmdSec = (_stricmp(secName, "OrbCmd") == 0);
                }
            } else if (inOrbCmdSec) {
                char* eq = std::strchr(line, '=');
                if (eq) {
                    *eq = '\0';
                    char* k = TrimAsciiInPlace(line);
                    char* v = TrimAsciiInPlace(eq + 1);
                    if (_stricmp(k, "Seq") == 0) {
                        char* endp = nullptr;
                        long long sv = std::strtoll(v, &endp, 10);
                        if (endp != v) outCmd.seq = static_cast<int64_t>(sv);
                    } else if (_stricmp(k, "Action") == 0) {
                        if (_stricmp(v, "set") == 0) {
                            outCmd.isSetAction = true;
                            outCmd.validAction = true;
                        } else if (_stricmp(v, "add") == 0) {
                            outCmd.isSetAction = false;
                            outCmd.validAction = true;
                        }
                    } else if (_stricmp(k, "ApplyRed") == 0) {
                        outCmd.applyRed = (std::atoi(v) != 0);
                    } else if (_stricmp(k, "ApplyPurple") == 0) {
                        outCmd.applyPurple = (std::atoi(v) != 0);
                    } else if (_stricmp(k, "RedOrbs") == 0) {
                        char* endp = nullptr;
                        long long rv = std::strtoll(v, &endp, 10);
                        if (endp != v) outCmd.redVal = static_cast<int64_t>(rv);
                    } else if (_stricmp(k, "PurpleOrbs") == 0) {
                        char* endp = nullptr;
                        long long pv = std::strtoll(v, &endp, 10);
                        if (endp != v) outCmd.purpleVal = static_cast<int64_t>(pv);
                    } else if (_stricmp(k, "ApplyDt") == 0) {
                        outCmd.applyDt = (std::atoi(v) != 0);
                    } else if (_stricmp(k, "DtFillMax") == 0) {
                        outCmd.dtFillMax = (std::atoi(v) != 0);
                    } else if (_stricmp(k, "DtRunes") == 0) {
                        char* endp = nullptr;
                        float dv = std::strtof(v, &endp);
                        if (endp != v && std::isfinite(dv)) outCmd.dtRunesVal = dv;
                    }
                }
            }
        }

        cur = lineEnd;
        if (saved != '\0') {
            ++cur;
            while (*cur == '\n' || *cur == '\r') ++cur;
        }
    }

    return (outCmd.seq > 0 && outCmd.validAction);
}

struct ExtPollGuard {
    std::atomic<bool>& flag;
    ~ExtPollGuard() { flag.store(false, std::memory_order_release); }
};

bool NormalizeSaveKey(const char* input, char* outKey, size_t outCap) {
    if (!input || !input[0] || !outKey || outCap < 2) return false;
    outKey[0] = '\0';
    const char* base = input;
    for (const char* p = input; *p; ++p) {
        if (*p == '/' || *p == '\\') base = p + 1;
    }
    char temp[128] = {};
    size_t len = std::strlen(base);
    if (len >= sizeof(temp)) return false;
    for (size_t i = 0; i < len; ++i) {
        unsigned char c = static_cast<unsigned char>(base[i]);
        temp[i] = (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : static_cast<char>(c);
    }
    if (len >= 4 && std::strcmp(temp + len - 4, ".sav") == 0) temp[len - 4] = '\0';
    size_t outLen = 0;
    for (size_t i = 0; temp[i]; ++i) {
        unsigned char c = static_cast<unsigned char>(temp[i]);
        bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
        if (outLen + 1 >= outCap) return false;
        outKey[outLen++] = ok ? static_cast<char>(c) : '_';
    }
    if (outLen == 0) return false; // Preserve '_' replacement results; only an empty key is invalid.
    outKey[outLen] = '\0';
    return true;
}

// Caller holds g_slotSwitchLock exclusively (no background write can start).
void ResetWriterGenerationLocked() {
    AcquireSRWLockExclusive(&g_writerWakeLock);
    g_dirtyGen = 0;
    g_savedGen = 0;
    g_savedGenAtomic.store(0, std::memory_order_release);
    g_firstDirtyMs = 0;
    g_lastDirtyMs = 0;
    g_urgentFlush = false;
    ReleaseSRWLockExclusive(&g_writerWakeLock);
}

} // namespace

// =========================================================================
// Pure Lookup Helpers
// =========================================================================
EnemyOrbBaseReward GetBaseRewardForCategory(EnemyOrbCategory cat) {
    switch (cat) {
        case EnemyOrbCategory::BiterLow:         return {   25, 0 };
        case EnemyOrbCategory::BiterHigh:        return {   40, 0 };
        case EnemyOrbCategory::Bomber:           return {   60, 0 };
        case EnemyOrbCategory::Viral:            return {   75, 0 };
        case EnemyOrbCategory::Screamer:         return {   80, 0 };
        case EnemyOrbCategory::Human:            return {   90, 0 };
        case EnemyOrbCategory::Toad:             return {  100, 0 };
        case EnemyOrbCategory::HumanElite:       return {  180, 0 };
        case EnemyOrbCategory::Bolter:           return {  250, 0 };
        case EnemyOrbCategory::GoonNormal:       return {  350, 0 };
        case EnemyOrbCategory::GoonHigh:         return {  500, 0 };
        case EnemyOrbCategory::Volatile:         return {  600, 0 };
        case EnemyOrbCategory::DemolisherNormal: return { 1000, 1 };
        case EnemyOrbCategory::AlphaVolatile:    return { 1500, 0 };
        case EnemyOrbCategory::DemolisherElite:  return { 2000, 2 };
        case EnemyOrbCategory::DemolisherFreak:  return { 2000, 3 };
        case EnemyOrbCategory::StoryBoss:        return { 2000, 0 };
        default:                                 return {    0, 0 };
    }
}

double GetSurvivorOrbMultiplier(int statusLevel) {
    int lv = ClampInt(statusLevel, 1, kMaxSurvivorLevel);
    return kSurvivorOrbMul[lv - 1];
}

int64_t ComputeScaledRedOrbs(int32_t baseRedOrbs, int statusLevel) {
    if (baseRedOrbs <= 0) return 0;
    double mul = GetSurvivorOrbMultiplier(statusLevel);
    return static_cast<int64_t>(std::llround(static_cast<double>(baseRedOrbs) * mul));
}

float GetBodyDamageForLevel(int level) {
    int lv = ClampInt(level, 1, kMaxDamageLevel);
    return kBodyDmg[lv - 1];
}

int64_t GetBodyUpgradeCostForNextLevel(int currentLevel) {
    if (currentLevel < 1 || currentLevel >= kMaxDamageLevel) return 0;
    return kBodyCost[currentLevel];
}

float GetMirageDamageForLevel(int level) {
    int lv = ClampInt(level, 1, kMaxDamageLevel);
    return kMirageDmg[lv - 1];
}

int64_t GetMirageUpgradeCostForNextLevel(int currentLevel) {
    if (currentLevel < 1 || currentLevel >= kMaxDamageLevel) return 0;
    return kMirageCost[currentLevel];
}

int64_t GetSkillUnlockCost(int idx) {
    if (idx < 0 || idx >= kMirageSkillCount) return 0;
    return kSkillUnlockCost[idx];
}

float GetMirageSkillDamageMul(int idx) {
    if (idx < 0 || idx >= kMirageSkillCount) return kMirageNormalDmgMul;
    return kMirageSkillDmgMul[idx];
}

int32_t GetDtExpandCostForNextRune(int currentMaxRunes, int preset) {
    if (currentMaxRunes < kMinDtRunes || currentMaxRunes >= kMaxDtRunes) return 0;
    int p = ClampInt(preset, 0, kDtPresetCount - 1);
    int tier = currentMaxRunes - kMinDtRunes;
    return kDtExpandCost[p][tier];
}

int32_t GetDtPresetTotalCost(int preset) {
    int p = ClampInt(preset, 0, kDtPresetCount - 1);
    return kDtPresetTotalCost[p];
}

const char* GetSkillDisplayNameEn(int idx) {
    switch (idx) {
        case kSkillSpiral:     return "Spiral Blades";
        case kSkillBlistering: return "Blistering Blades";
        case kSkillStorm:      return "Storm Blades";
        case kSkillHeavyRain:  return "Heavy Rain Blades";
        default:               return "Unknown Skill";
    }
}

const char* GetSkillDisplayNameZh(int idx) {
    // Official DMC5 Simplified Chinese (SkillName_G.msg.14 lang=13 zh-CN):
    //   1480 SPIRAL BLADES     -> 环形幻剑阵
    //   1500 BLISTERING BLADES -> 急袭幻剑阵
    //   1490 STORM BLADES      -> 怒风幻剑阵
    //   1510 HEAVY RAIN BLADES -> 暴雨幻剑阵
    switch (idx) {
        case kSkillSpiral:     return "\xE7\x8E\xAF\xE5\xBD\xA2\xE5\xB9\xBB\xE5\x89\x91\xE9\x98\xB5"; // 环形幻剑阵
        case kSkillBlistering: return "\xE6\x80\xA5\xE8\xA2\xAD\xE5\xB9\xBB\xE5\x89\x91\xE9\x98\xB5"; // 急袭幻剑阵
        case kSkillStorm:      return "\xE6\x80\x92\xE9\xA3\x8E\xE5\xB9\xBB\xE5\x89\x91\xE9\x98\xB5"; // 怒风幻剑阵
        case kSkillHeavyRain:  return "\xE6\x9A\xB4\xE9\x9B\xA8\xE5\xB9\xBB\xE5\x89\x91\xE9\x98\xB5"; // 暴雨幻剑阵
        default:               return "\xE6\x9C\xAA\xE7\x9F\xA5\xE6\x8A\x80\xE8\x83\xBD";             // 未知技能
    }
}

// =========================================================================
// Thread-Safe Persistence, Query & Mutation API
// =========================================================================
const char* GetProgressionFilePath() {
    g_progDetaching.store(false, std::memory_order_release);

    AcquireSRWLockExclusive(&g_progLock);
    EnsureProgressionPathLocked();
    ReleaseSRWLockExclusive(&g_progLock);
    return g_progPath;
}

const char* GetExternalOrbCmdFilePath() {
    g_progDetaching.store(false, std::memory_order_release);

    AcquireSRWLockExclusive(&g_progLock);
    EnsureProgressionPathLocked();
    ReleaseSRWLockExclusive(&g_progLock);
    return g_extCmdPath;
}

bool NormalizeSaveSlotKey(const char* rawKey, char* outKey, size_t outCap) {
    return NormalizeSaveKey(rawKey, outKey, outCap);
}

bool SetActiveSaveSlot(const char* saveKey) {
    char normalized[128] = {};
    if (!NormalizeSaveKey(saveKey, normalized, sizeof(normalized))) return false;

    AcquireSRWLockExclusive(&g_slotSwitchLock);
    AcquireSRWLockExclusive(&g_progLock);
    if (std::strcmp(g_activeSaveKey, normalized) == 0) {
        ReleaseSRWLockExclusive(&g_progLock);
        ReleaseSRWLockExclusive(&g_slotSwitchLock);
        return true;
    }

    const bool hadSlot = g_activeSaveBound.load(std::memory_order_acquire);
    char oldKey[128] = {};
    char oldPath[MAX_PATH] = {};
    std::snprintf(oldKey, sizeof(oldKey), "%s", g_activeSaveKey);
    std::snprintf(oldPath, sizeof(oldPath), "%s", g_progPath);
    const bool oldDirty = hadSlot && g_progPath[0] &&
                          g_prog.mutationGen > g_savedGenAtomic.load(std::memory_order_acquire);
    ProgressionSnapshot oldSnap = BuildSnapshotLocked();
    ReleaseSRWLockExclusive(&g_progLock);

    if (oldDirty) FlushActiveSlotToDiskLocked(true);

    // The old slot has been fully synchronized. Its writer generation must not
    // mark the newly loaded slot as already saved (generations are slot-local).
    ResetWriterGenerationLocked();

    AcquireSRWLockExclusive(&g_progLock);
    std::snprintf(g_activeSaveKey, sizeof(g_activeSaveKey), "%s", normalized);
    EnsureProgressionPathLocked();
    ResetProgressionStateLocked(true);
    ResetOrbHudTransientLocked();
    g_prog.purpleOrbPreset = ClampInt(ReadConfiguredPurpleOrbPreset(g_prog.purpleOrbPreset),
                                      0, kDtPresetCount - 1);
    bool needPersist = false;
    const bool existed = LoadProgressionFileLocked(g_progPath, &needPersist);
    g_prog.loaded = true;
    ++g_prog.mutationGen;
    SyncFastMirrorsLocked();
    g_activeSaveBound.store(true, std::memory_order_release);
    g_orbHud.currentRedOrbs = g_prog.redOrbs;
    g_orbHud.currentPurpleOrbs = g_prog.purpleOrbs;
    const ProgressionSnapshot loaded = BuildSnapshotLocked();
    const uint64_t loadGen = g_prog.mutationGen;
    char newPath[MAX_PATH] = {};
    std::snprintf(newPath, sizeof(newPath), "%s", g_progPath);
    ReleaseSRWLockExclusive(&g_progLock);

    AcquireSRWLockExclusive(&g_writerWakeLock);
    if (!needPersist) {
        g_savedGen = g_dirtyGen = loadGen;
        g_savedGenAtomic.store(loadGen, std::memory_order_release);
    } else {
        g_dirtyGen = loadGen;
        g_lastDirtyMs = g_firstDirtyMs = GetTickCount64();
        g_urgentFlush = true;
    }
    EnsureWriterThreadStartedLocked();
    if (needPersist) WakeConditionVariable(&g_writerCv);
    ReleaseSRWLockExclusive(&g_writerWakeLock);

    g_cfg.purpleOrbPreset = loaded.purpleOrbPreset;
    g_cfg.dtMaxRunes = loaded.dtMaxRunes;
    g_state.dtCurrentRunes = std::max(0.0f, std::min(static_cast<float>(loaded.dtMaxRunes),
                                                    g_state.dtCurrentRunes));
    LogMsg("Save slot switch: '%s' (%s, dirty=%d) -> '%s' | hit=%d normalizePersist=%d | "
           "Red=%lld Purple=%d BodyLv=%d MirageLv=%d Skills=0x%X DtMax=%d Preset=%d | %s",
           oldKey[0] ? oldKey : "<none>", hadSlot ? "bound" : "unbound", oldDirty ? 1 : 0,
           normalized, existed ? 1 : 0, needPersist ? 1 : 0,
           static_cast<long long>(loaded.redOrbs), static_cast<int>(loaded.purpleOrbs),
           static_cast<int>(loaded.yamatoDamageLevel), static_cast<int>(loaded.mirageDamageLevel),
           static_cast<unsigned>(loaded.unlockedSkillsMask), static_cast<int>(loaded.dtMaxRunes),
           static_cast<int>(loaded.purpleOrbPreset), newPath);
    ReleaseSRWLockExclusive(&g_slotSwitchLock);
    return true;
}

void ClearActiveSaveSlot() {
    AcquireSRWLockExclusive(&g_slotSwitchLock);
    AcquireSRWLockExclusive(&g_progLock);
    if (!g_activeSaveBound.load(std::memory_order_acquire)) {
        ReleaseSRWLockExclusive(&g_progLock);
        ReleaseSRWLockExclusive(&g_slotSwitchLock);
        return;
    }
    char oldKey[128] = {};
    std::snprintf(oldKey, sizeof(oldKey), "%s", g_activeSaveKey);
    const bool dirty = g_progPath[0] &&
                       g_prog.mutationGen > g_savedGenAtomic.load(std::memory_order_acquire);
    const ProgressionSnapshot oldSnap = BuildSnapshotLocked();
    ReleaseSRWLockExclusive(&g_progLock);

    if (dirty) FlushActiveSlotToDiskLocked(true);
    ResetWriterGenerationLocked();

    AcquireSRWLockExclusive(&g_progLock);
    g_activeSaveKey[0] = '\0';
    EnsureProgressionPathLocked();
    ResetProgressionStateLocked(true);
    ResetOrbHudTransientLocked();
    SyncFastMirrorsLocked();
    ++g_prog.mutationGen;
    g_activeSaveBound.store(false, std::memory_order_release);
    const int32_t preset = g_prog.purpleOrbPreset;
    ReleaseSRWLockExclusive(&g_progLock);

    g_cfg.purpleOrbPreset = preset;
    g_cfg.dtMaxRunes = kMinDtRunes;
    g_state.dtCurrentRunes = std::max(0.0f, std::min(static_cast<float>(kMinDtRunes),
                                                    g_state.dtCurrentRunes));
    LogMsg("Save slot cleared: '%s' -> <none>, dirty=%d flushed; defaults Red=%lld Purple=%d "
           "BodyLv=%d MirageLv=%d Skills=0x%X DtMax=%d Preset=%d",
           oldKey, dirty ? 1 : 0, static_cast<long long>(oldSnap.redOrbs),
           static_cast<int>(oldSnap.purpleOrbs), static_cast<int>(oldSnap.yamatoDamageLevel),
           static_cast<int>(oldSnap.mirageDamageLevel), static_cast<unsigned>(oldSnap.unlockedSkillsMask),
           static_cast<int>(oldSnap.dtMaxRunes), static_cast<int>(preset));
    ReleaseSRWLockExclusive(&g_slotSwitchLock);
}

bool HasActiveSaveSlot() {
    return g_activeSaveBound.load(std::memory_order_acquire);
}

const char* GetActiveSaveSlotKey() {
    // Return a stable copy: the caller may compare while the game thread switches slots,
    // and a pointer into the mutable shared buffer could dangle after the lock is released.
    static thread_local char s_keyCopy[128] = {};
    AcquireSRWLockShared(&g_progLock);
    std::snprintf(s_keyCopy, sizeof(s_keyCopy), "%s", g_activeSaveKey);
    ReleaseSRWLockShared(&g_progLock);
    return s_keyCopy;
}

bool LoadProgression() {
    g_progDetaching.store(false, std::memory_order_release);

    AcquireSRWLockExclusive(&g_progLock);
    EnsureProgressionPathLocked();
    // Startup is unbound: never read or write the legacy global yamato_progression.ini.
    g_activeSaveKey[0] = '\0';
    g_activeSaveBound.store(false, std::memory_order_release);
    g_progPath[0] = '\0';
    ResetProgressionStateLocked(false);
    ResetOrbHudTransientLocked();
    g_prog.purpleOrbPreset = ClampInt(ReadConfiguredPurpleOrbPreset(g_cfg.purpleOrbPreset),
                                      0, kDtPresetCount - 1);

    g_lastCmdWriteHi = 0;
    g_lastCmdWriteLo = 0;
    g_lastCmdSizeLow = 0;

    // Guard against a leftover yamato_orb_cmd.ini from a prior session being replayed into a
    // freshly bound save slot: its Seq is baselined into the GLOBAL floor (never per slot), so an
    // external orb command can only ever be applied once, no matter which save slot is active.
    WIN32_FILE_ATTRIBUTE_DATA cmdAttr{};
    if (g_extCmdPath[0] &&
        GetFileAttributesExA(g_extCmdPath, GetFileExInfoStandard, &cmdAttr) &&
        !(cmdAttr.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
        ExternalOrbCmd existingCmd{};
        if (ParseExternalOrbCmdFile(g_extCmdPath, existingCmd) && existingCmd.seq > 0) {
            const int64_t floorSeq = g_extCmdSeqFloor.load(std::memory_order_acquire);
            if (existingCmd.seq > floorSeq) {
                LogMsg("Progression: baselined stale yamato_orb_cmd.ini Seq=%lld (global floor=%lld)",
                       static_cast<long long>(existingCmd.seq),
                       static_cast<long long>(floorSeq));
                g_extCmdSeqFloor.store(existingCmd.seq, std::memory_order_release);
            }
            g_prog.lastExternalCmdSeq = std::max<int64_t>(g_prog.lastExternalCmdSeq, existingCmd.seq);
        }
        g_lastCmdWriteHi = cmdAttr.ftLastWriteTime.dwHighDateTime;
        g_lastCmdWriteLo = cmdAttr.ftLastWriteTime.dwLowDateTime;
        g_lastCmdSizeLow = cmdAttr.nFileSizeLow;
    }

    g_prog.loaded = true;
    ++g_prog.mutationGen;
    const uint64_t loadGen = g_prog.mutationGen;
    g_orbHud.currentRedOrbs    = g_prog.redOrbs;
    g_orbHud.currentPurpleOrbs = g_prog.purpleOrbs;
    SyncFastMirrorsLocked();

    int32_t loadedDtMax  = g_prog.dtMaxRunes;
    int32_t loadedPreset = g_prog.purpleOrbPreset;
    ProgressionSnapshot snap = BuildSnapshotLocked();
    ReleaseSRWLockExclusive(&g_progLock);

    g_cfg.purpleOrbPreset = loadedPreset;
    SyncDtCapToRuntime(loadedDtMax, false);

    AcquireSRWLockExclusive(&g_writerWakeLock);
    if (loadGen > g_savedGen) {
        g_savedGen = loadGen;
        g_savedGenAtomic.store(loadGen, std::memory_order_release);
    }
    if (g_dirtyGen < loadGen) {
        g_dirtyGen = loadGen;
    }
    EnsureWriterThreadStartedLocked();
    ReleaseSRWLockExclusive(&g_writerWakeLock);

    // Startup never touches the legacy global progression file.

    LogMsg("Progression initialized (save-slot scoped): preset=%d, no save slot bound yet | per-slot files -> %s\\<save_key>.ini",
           static_cast<int>(snap.purpleOrbPreset),
           g_savesDirPath);
    return true;
}

bool SaveProgressionAtomic() {
    if (!HasActiveSaveSlot()) return false;
    AcquireSRWLockExclusive(&g_slotSwitchLock);
    if (!HasActiveSaveSlot()) {
        ReleaseSRWLockExclusive(&g_slotSwitchLock);
        return false;
    }
    bool    doIniPreset = false;
    int32_t iniPreset   = 1;
    AcquireSRWLockExclusive(&g_writerWakeLock);
    if (g_dirtyIniPreset) {
        doIniPreset      = true;
        iniPreset        = g_pendingIniPreset;
        g_dirtyIniPreset = false;
    }
    ReleaseSRWLockExclusive(&g_writerWakeLock);

    if (doIniPreset && g_iniPath[0]) {
        char pBuf[16] = {};
        std::snprintf(pBuf, sizeof(pBuf), "%d", static_cast<int>(iniPreset));
        WritePrivateProfileStringA("Progression", "PurpleOrbPreset", pBuf, g_iniPath);
    }
    const bool ok = FlushActiveSlotToDiskLocked(false);
    ReleaseSRWLockExclusive(&g_slotSwitchLock);
    return ok;
}

void FlushPendingAsync() {
    if (g_progDetaching.load(std::memory_order_acquire)) return;
    AcquireSRWLockExclusive(&g_writerWakeLock);
    if (g_dirtyGen > g_savedGen || g_dirtyIniPreset) {
        g_urgentFlush = true;
        EnsureWriterThreadStartedLocked();
        if (g_writerRunning) {
            WakeConditionVariable(&g_writerCv);
        }
    }
    ReleaseSRWLockExclusive(&g_writerWakeLock);
}

void FlushAndShutdown(bool isProcessDetach) {
    if (isProcessDetach) {
        // OS Loader Lock active (DLL_PROCESS_DETACH with lpvReserved != nullptr):
        // NEVER call WaitForSingleObject on worker thread or block on SRWLOCKs!
        g_progDetaching.store(true, std::memory_order_release);
        if (TryAcquireSRWLockExclusive(&g_saveFileLock)) {
            ProgressionSnapshot snap{};
            uint64_t snapGen = 0;
            char dstPath[MAX_PATH] = {};
            bool gotProg = false;
            if (TryAcquireSRWLockShared(&g_progLock)) {
                snap    = BuildSnapshotLocked();
                snapGen = g_prog.mutationGen;
                std::snprintf(dstPath, sizeof(dstPath), "%s", g_progPath);
                gotProg = true;
                ReleaseSRWLockShared(&g_progLock);
            }
            if (gotProg && dstPath[0] && snapGen > g_savedGenAtomic.load(std::memory_order_acquire)) {
                if (WriteSnapshotToDiskRaw(snap, dstPath, false)) {
                    g_savedGenAtomic.store(snapGen, std::memory_order_release);
                }
            }
            ReleaseSRWLockExclusive(&g_saveFileLock);
        }
        return;
    }

    HANDLE h = nullptr;
    AcquireSRWLockExclusive(&g_writerWakeLock);
    g_writerStop    = true;
    g_urgentFlush   = true;
    h               = g_writerThread;
    g_writerThread  = nullptr;
    g_writerRunning = false;
    WakeAllConditionVariable(&g_writerCv);
    ReleaseSRWLockExclusive(&g_writerWakeLock);

    if (h) {
        WaitForSingleObject(h, 5000);
        CloseHandle(h);
    }

    bool    needFinal   = false;
    bool    doIniPreset = false;
    int32_t iniPreset   = 1;
    AcquireSRWLockExclusive(&g_writerWakeLock);
    needFinal        = (g_dirtyGen > g_savedGen) || g_dirtyIniPreset;
    doIniPreset      = g_dirtyIniPreset;
    iniPreset        = g_pendingIniPreset;
    g_dirtyIniPreset = false;
    ReleaseSRWLockExclusive(&g_writerWakeLock);

    if (doIniPreset && g_iniPath[0]) {
        char pBuf[16] = {};
        std::snprintf(pBuf, sizeof(pBuf), "%d", static_cast<int>(iniPreset));
        WritePrivateProfileStringA("Progression", "PurpleOrbPreset", pBuf, g_iniPath);
    }
    if (needFinal) {
        WriteProgressionFileAtomicImpl();
    }
}

ProgressionSnapshot GetProgressionSnapshot() {
    AcquireSRWLockShared(&g_progLock);
    ProgressionSnapshot s = BuildSnapshotLocked();
    ReleaseSRWLockShared(&g_progLock);
    return s;
}

OrbHudEventState GetOrbHudEventState() {
    AcquireSRWLockShared(&g_progLock);
    OrbHudEventState ev = g_orbHud;
    ReleaseSRWLockShared(&g_progLock);
    return ev;
}

float GetCurrentBodyDamage() {
    int lv = ClampInt(g_fastBodyLv.load(std::memory_order_acquire), 1, kMaxDamageLevel);
    return kBodyDmg[lv - 1];
}

float GetCurrentMirageBaseDamage() {
    int lv = ClampInt(g_fastMirageLv.load(std::memory_order_acquire), 1, kMaxDamageLevel);
    return kMirageDmg[lv - 1];
}

int32_t GetCurrentDtMaxRunes() {
    return ClampInt(g_fastDtMaxRunes.load(std::memory_order_acquire), kMinDtRunes, kMaxDtRunes);
}

bool IsSkillUnlocked(int idx) {
    if (idx < 0 || idx >= kMirageSkillCount) return false;
    uint32_t mask = g_fastSkillMask.load(std::memory_order_acquire);
    return (mask & (1u << idx)) != 0u;
}

bool IsPortalUnlocked() {
    // Lock-free fast path (bit4 of the mirrored skill mask)
    uint32_t mask = g_fastSkillMask.load(std::memory_order_acquire);
    return (mask & kSkillBitPortal) != 0u;
}

int64_t GetPortalUnlockCost() {
    return kPortalUnlockCost;
}

// =========================================================================
// Spatial Portal ("其他" category) — one-off 500,000 Red Orb unlock
// =========================================================================
// The unlock state is bit4 (kSkillBitPortal) of unlockedSkillsMask, so it rides on the
// very same "UnlockedSkillsMask" INI key as the Mirage skills (legacy saves => bit4 = 0).
// totalSpentRedOrbs / full-reset refunds pick the 500,000 up automatically through
// ComputeTotalSpentRedLocked().
UpgradeResult TryUnlockPortal() {
    if (!HasActiveSaveSlot()) return UpgradeResult::InvalidArgument;

    AcquireSRWLockExclusive(&g_progLock);
    if (!g_activeSaveBound.load(std::memory_order_acquire)) {
        ReleaseSRWLockExclusive(&g_progLock);
        return UpgradeResult::InvalidArgument;
    }
    if ((g_prog.unlockedSkillsMask & kSkillBitPortal) != 0u) {
        ReleaseSRWLockExclusive(&g_progLock);
        return UpgradeResult::AlreadyMaxOrUnlocked;
    }
    if (g_prog.redOrbs < kPortalUnlockCost) {
        ReleaseSRWLockExclusive(&g_progLock);
        return UpgradeResult::InsufficientRedOrbs;
    }

    g_prog.redOrbs -= kPortalUnlockCost;
    g_prog.unlockedSkillsMask |= kSkillBitPortal;
    const uint64_t mutGen = ++g_prog.mutationGen;
    RecordOrbDeltaLocked(-kPortalUnlockCost, 0, true, true);
    SyncFastMirrorsLocked(); // g_fastSkillMask |= kSkillBitPortal

    const int64_t remRed = g_prog.redOrbs;
    ReleaseSRWLockExclusive(&g_progLock);

    // Atomic persist: UnlockedSkillsMask bit4 + the reduced Red Orb balance
    ScheduleProgressionSave(mutGen, true);
    LogMsg("Unlock Spatial Portal (bit4, mask=0x%X), spent %lld Red Orbs (rem=%lld)",
           static_cast<unsigned>(g_fastSkillMask.load(std::memory_order_acquire)),
           static_cast<long long>(kPortalUnlockCost), static_cast<long long>(remRed));
    return UpgradeResult::Ok;
}

UpgradeResult TryRefundPortal() {
    if (!HasActiveSaveSlot()) return UpgradeResult::InvalidArgument;

    AcquireSRWLockExclusive(&g_progLock);
    if (!g_activeSaveBound.load(std::memory_order_acquire)) {
        ReleaseSRWLockExclusive(&g_progLock);
        return UpgradeResult::InvalidArgument;
    }
    if ((g_prog.unlockedSkillsMask & kSkillBitPortal) == 0u) {
        ReleaseSRWLockExclusive(&g_progLock);
        return UpgradeResult::NothingToRefund;
    }

    g_prog.unlockedSkillsMask &= ~kSkillBitPortal;
    g_prog.redOrbs += kPortalUnlockCost;
    const uint64_t mutGen = ++g_prog.mutationGen;
    RecordOrbDeltaLocked(kPortalUnlockCost, 0, false, true);
    SyncFastMirrorsLocked(); // g_fastSkillMask &= ~kSkillBitPortal

    const int64_t newRed = g_prog.redOrbs;
    ReleaseSRWLockExclusive(&g_progLock);

    ScheduleProgressionSave(mutGen, true);
    LogMsg("Refund Spatial Portal (bit4 cleared), refunded +%lld Red Orbs (bal=%lld)",
           static_cast<long long>(kPortalUnlockCost), static_cast<long long>(newRed));
    return UpgradeResult::Ok;
}

// Out-param compatibility overloads (identical semantics). The first parameter carries
// NO default value, so the zero-argument overloads above remain unambiguous.
bool TryUnlockPortal(UpgradeResult* outResult, int64_t* outDeficit) {
    if (outDeficit) *outDeficit = 0;
    const UpgradeResult res = TryUnlockPortal();
    if (outResult) *outResult = res;
    if (res == UpgradeResult::InsufficientRedOrbs && outDeficit) {
        const int64_t bal = GetProgressionSnapshot().redOrbs;
        *outDeficit = (kPortalUnlockCost > bal) ? (kPortalUnlockCost - bal) : 0;
    }
    return (res == UpgradeResult::Ok);
}

bool TryRefundPortal(UpgradeResult* outRes, int64_t* outRefunded) {
    if (outRefunded) *outRefunded = 0;
    const UpgradeResult res = TryRefundPortal();
    if (outRes) *outRes = res;
    if (outRefunded && res == UpgradeResult::Ok) *outRefunded = kPortalUnlockCost;
    return (res == UpgradeResult::Ok);
}

bool TryUpgradeBodyDamage(UpgradeResult* outResult, int64_t* outDeficit) {
    if (outDeficit) *outDeficit = 0;
    if (outResult) *outResult = UpgradeResult::InvalidArgument;
    if (!HasActiveSaveSlot()) return false;

    AcquireSRWLockExclusive(&g_progLock);
    if (!g_activeSaveBound.load(std::memory_order_acquire)) {
        ReleaseSRWLockExclusive(&g_progLock);
        return false;
    }
    if (g_prog.yamatoDamageLevel >= kMaxDamageLevel) {
        ReleaseSRWLockExclusive(&g_progLock);
        if (outResult) *outResult = UpgradeResult::AlreadyMaxOrUnlocked;
        return false;
    }

    int64_t cost = GetBodyUpgradeCostForNextLevel(g_prog.yamatoDamageLevel);
    if (g_prog.redOrbs < cost) {
        int64_t deficit = cost - g_prog.redOrbs;
        ReleaseSRWLockExclusive(&g_progLock);
        if (outDeficit) *outDeficit = deficit;
        if (outResult) *outResult = UpgradeResult::InsufficientRedOrbs;
        return false;
    }

    g_prog.redOrbs -= cost;
    g_prog.yamatoDamageLevel += 1;
    uint64_t mutGen = ++g_prog.mutationGen;
    RecordOrbDeltaLocked(-cost, 0, true, true);
    SyncFastMirrorsLocked();

    int32_t newLv   = g_prog.yamatoDamageLevel;
    int64_t remRed  = g_prog.redOrbs;
    ReleaseSRWLockExclusive(&g_progLock);

    ScheduleProgressionSave(mutGen, true);
    if (outResult) *outResult = UpgradeResult::Ok;
    LogMsg("Upgrade BodyDamage -> Lv.%d (%.0f DMG), spent %lld Red Orbs (rem=%lld)",
           static_cast<int>(newLv), GetBodyDamageForLevel(newLv),
           static_cast<long long>(cost), static_cast<long long>(remRed));
    return true;
}

bool TryUpgradeMirageDamage(UpgradeResult* outResult, int64_t* outDeficit) {
    if (outDeficit) *outDeficit = 0;
    if (outResult) *outResult = UpgradeResult::InvalidArgument;
    if (!HasActiveSaveSlot()) return false;

    AcquireSRWLockExclusive(&g_progLock);
    if (!g_activeSaveBound.load(std::memory_order_acquire)) {
        ReleaseSRWLockExclusive(&g_progLock);
        if (outResult) *outResult = UpgradeResult::InvalidArgument;
        return false;
    }
    if (g_prog.mirageDamageLevel >= kMaxDamageLevel) {
        ReleaseSRWLockExclusive(&g_progLock);
        if (outResult) *outResult = UpgradeResult::AlreadyMaxOrUnlocked;
        return false;
    }

    int64_t cost = GetMirageUpgradeCostForNextLevel(g_prog.mirageDamageLevel);
    if (g_prog.redOrbs < cost) {
        int64_t deficit = cost - g_prog.redOrbs;
        ReleaseSRWLockExclusive(&g_progLock);
        if (outDeficit) *outDeficit = deficit;
        if (outResult) *outResult = UpgradeResult::InsufficientRedOrbs;
        return false;
    }

    g_prog.redOrbs -= cost;
    g_prog.mirageDamageLevel += 1;
    uint64_t mutGen = ++g_prog.mutationGen;
    RecordOrbDeltaLocked(-cost, 0, true, true);
    SyncFastMirrorsLocked();

    int32_t newLv  = g_prog.mirageDamageLevel;
    int64_t remRed = g_prog.redOrbs;
    ReleaseSRWLockExclusive(&g_progLock);

    ScheduleProgressionSave(mutGen, true);
    if (outResult) *outResult = UpgradeResult::Ok;
    LogMsg("Upgrade MirageDamage -> Lv.%d (M=%.0f), spent %lld Red Orbs (rem=%lld)",
           static_cast<int>(newLv), GetMirageDamageForLevel(newLv),
           static_cast<long long>(cost), static_cast<long long>(remRed));
    return true;
}

bool TryUnlockMirageSkill(int idx, UpgradeResult* outResult, int64_t* outDeficit) {
    if (outDeficit) *outDeficit = 0;
    if (outResult) *outResult = UpgradeResult::InvalidArgument;
    if (idx < 0 || idx >= kMirageSkillCount || !HasActiveSaveSlot()) return false;

    uint32_t bit = (1u << idx);
    AcquireSRWLockExclusive(&g_progLock);
    if (!g_activeSaveBound.load(std::memory_order_acquire)) {
        ReleaseSRWLockExclusive(&g_progLock);
        return false;
    }
    if ((g_prog.unlockedSkillsMask & bit) != 0u) {
        ReleaseSRWLockExclusive(&g_progLock);
        if (outResult) *outResult = UpgradeResult::AlreadyMaxOrUnlocked;
        return false;
    }

    int64_t cost = kSkillUnlockCost[idx];
    if (g_prog.redOrbs < cost) {
        int64_t deficit = cost - g_prog.redOrbs;
        ReleaseSRWLockExclusive(&g_progLock);
        if (outDeficit) *outDeficit = deficit;
        if (outResult) *outResult = UpgradeResult::InsufficientRedOrbs;
        return false;
    }

    g_prog.redOrbs -= cost;
    g_prog.unlockedSkillsMask |= bit;
    uint64_t mutGen = ++g_prog.mutationGen;
    RecordOrbDeltaLocked(-cost, 0, true, true);
    SyncFastMirrorsLocked();

    uint32_t newMask = g_prog.unlockedSkillsMask;
    int64_t  remRed  = g_prog.redOrbs;
    ReleaseSRWLockExclusive(&g_progLock);

    ScheduleProgressionSave(mutGen, true);
    if (outResult) *outResult = UpgradeResult::Ok;
    LogMsg("Unlock MirageSkill[%d] '%s' (mask=0x%X), spent %lld Red Orbs (rem=%lld)",
           idx, GetSkillDisplayNameEn(idx), static_cast<unsigned>(newMask),
           static_cast<long long>(cost), static_cast<long long>(remRed));
    return true;
}

bool TryExpandDtGauge(UpgradeResult* outResult, int32_t* outDeficit) {
    if (outDeficit) *outDeficit = 0;
    if (outResult) *outResult = UpgradeResult::InvalidArgument;
    if (!HasActiveSaveSlot()) return false;

    AcquireSRWLockExclusive(&g_progLock);
    if (!g_activeSaveBound.load(std::memory_order_acquire)) {
        ReleaseSRWLockExclusive(&g_progLock);
        return false;
    }
    if (g_prog.dtMaxRunes >= kMaxDtRunes) {
        ReleaseSRWLockExclusive(&g_progLock);
        if (outResult) *outResult = UpgradeResult::AlreadyMaxOrUnlocked;
        return false;
    }

    int32_t cost = GetDtExpandCostForNextRune(g_prog.dtMaxRunes, g_prog.purpleOrbPreset);
    if (g_prog.purpleOrbs < cost) {
        int32_t deficit = cost - g_prog.purpleOrbs;
        ReleaseSRWLockExclusive(&g_progLock);
        if (outDeficit) *outDeficit = deficit;
        if (outResult) *outResult = UpgradeResult::InsufficientPurpleOrbs;
        return false;
    }

    int tier = g_prog.dtMaxRunes - kMinDtRunes;
    g_prog.purpleOrbs -= cost;
    if (tier >= 0 && tier < kDtExpandTiers) {
        g_prog.dtTierPaidCost[tier] = cost;
    }
    g_prog.dtMaxRunes += 1;
    uint64_t mutGen = ++g_prog.mutationGen;
    RecordOrbDeltaLocked(0, -cost, true, true);
    SyncFastMirrorsLocked();

    int32_t newDtMax  = g_prog.dtMaxRunes;
    int32_t remPurple = g_prog.purpleOrbs;
    ReleaseSRWLockExclusive(&g_progLock);

    // Immediately raise live DT cap and grant the newly unlocked rune cleanly
    SyncDtCapToRuntime(newDtMax, true);
    ScheduleProgressionSave(mutGen, true);
    if (outResult) *outResult = UpgradeResult::Ok;
    LogMsg("Expand DT Gauge -> %d/%d runes, spent %d Purple Orbs (tier=%d paid=%d rem=%d curDT=%.2f)",
           static_cast<int>(newDtMax), kMaxDtRunes,
           static_cast<int>(cost), tier, static_cast<int>(cost),
           static_cast<int>(remPurple), g_state.dtCurrentRunes);
    return true;
}

bool TryRefundBodyDamage(UpgradeResult* outRes, int64_t* outRefunded) {
    if (outRefunded) *outRefunded = 0;
    if (outRes) *outRes = UpgradeResult::InvalidArgument;
    if (!HasActiveSaveSlot()) return false;

    AcquireSRWLockExclusive(&g_progLock);
    if (!g_activeSaveBound.load(std::memory_order_acquire)) {
        ReleaseSRWLockExclusive(&g_progLock);
        if (outRes) *outRes = UpgradeResult::InvalidArgument;
        return false;
    }
    if (g_prog.yamatoDamageLevel <= 1) {
        ReleaseSRWLockExclusive(&g_progLock);
        if (outRes) *outRes = UpgradeResult::NothingToRefund;
        return false;
    }

    int64_t refund = kBodyCost[g_prog.yamatoDamageLevel - 1];
    g_prog.yamatoDamageLevel -= 1;
    g_prog.redOrbs += refund;
    uint64_t mutGen = ++g_prog.mutationGen;
    RecordOrbDeltaLocked(refund, 0, false, true);
    SyncFastMirrorsLocked();

    int32_t newLv  = g_prog.yamatoDamageLevel;
    int64_t newRed = g_prog.redOrbs;
    ReleaseSRWLockExclusive(&g_progLock);

    ScheduleProgressionSave(mutGen, true);
    if (outRefunded) *outRefunded = refund;
    if (outRes) *outRes = UpgradeResult::Ok;
    LogMsg("Refund BodyDamage -> Lv.%d (%.0f DMG), refunded +%lld Red Orbs (bal=%lld)",
           static_cast<int>(newLv), GetBodyDamageForLevel(newLv),
           static_cast<long long>(refund), static_cast<long long>(newRed));
    return true;
}

bool TryRefundMirageDamage(UpgradeResult* outRes, int64_t* outRefunded) {
    if (outRefunded) *outRefunded = 0;
    if (outRes) *outRes = UpgradeResult::InvalidArgument;
    if (!HasActiveSaveSlot()) return false;

    AcquireSRWLockExclusive(&g_progLock);
    if (!g_activeSaveBound.load(std::memory_order_acquire)) {
        ReleaseSRWLockExclusive(&g_progLock);
        if (outRes) *outRes = UpgradeResult::InvalidArgument;
        return false;
    }
    if (g_prog.mirageDamageLevel <= 1) {
        ReleaseSRWLockExclusive(&g_progLock);
        if (outRes) *outRes = UpgradeResult::NothingToRefund;
        return false;
    }

    int64_t refund = kMirageCost[g_prog.mirageDamageLevel - 1];
    g_prog.mirageDamageLevel -= 1;
    g_prog.redOrbs += refund;
    uint64_t mutGen = ++g_prog.mutationGen;
    RecordOrbDeltaLocked(refund, 0, false, true);
    SyncFastMirrorsLocked();

    int32_t newLv  = g_prog.mirageDamageLevel;
    int64_t newRed = g_prog.redOrbs;
    ReleaseSRWLockExclusive(&g_progLock);

    ScheduleProgressionSave(mutGen, true);
    if (outRefunded) *outRefunded = refund;
    if (outRes) *outRes = UpgradeResult::Ok;
    LogMsg("Refund MirageDamage -> Lv.%d (M=%.0f), refunded +%lld Red Orbs (bal=%lld)",
           static_cast<int>(newLv), GetMirageDamageForLevel(newLv),
           static_cast<long long>(refund), static_cast<long long>(newRed));
    return true;
}

bool TryRefundMirageSkill(int skillIdx, UpgradeResult* outRes, int64_t* outRefunded) {
    if (outRefunded) *outRefunded = 0;
    if (outRes) *outRes = UpgradeResult::InvalidArgument;
    if (skillIdx < 0 || skillIdx >= kMirageSkillCount || !HasActiveSaveSlot()) return false;

    uint32_t bit = (1u << skillIdx);
    AcquireSRWLockExclusive(&g_progLock);
    if (!g_activeSaveBound.load(std::memory_order_acquire)) {
        ReleaseSRWLockExclusive(&g_progLock);
        return false;
    }
    if ((g_prog.unlockedSkillsMask & bit) == 0u) {
        ReleaseSRWLockExclusive(&g_progLock);
        if (outRes) *outRes = UpgradeResult::NothingToRefund;
        return false;
    }

    int64_t refund = kSkillUnlockCost[skillIdx];
    g_prog.unlockedSkillsMask &= ~bit;
    g_prog.redOrbs += refund;
    uint64_t mutGen = ++g_prog.mutationGen;
    RecordOrbDeltaLocked(refund, 0, false, true);
    SyncFastMirrorsLocked();

    uint32_t newMask = g_prog.unlockedSkillsMask;
    int64_t  newRed  = g_prog.redOrbs;
    ReleaseSRWLockExclusive(&g_progLock);

    ScheduleProgressionSave(mutGen, true);
    if (outRefunded) *outRefunded = refund;
    if (outRes) *outRes = UpgradeResult::Ok;
    LogMsg("Refund MirageSkill[%d] '%s' (mask=0x%X), refunded +%lld Red Orbs (bal=%lld)",
           skillIdx, GetSkillDisplayNameEn(skillIdx), static_cast<unsigned>(newMask),
           static_cast<long long>(refund), static_cast<long long>(newRed));
    return true;
}

bool TryRefundDtGauge(UpgradeResult* outRes, int32_t* outRefunded) {
    if (outRefunded) *outRefunded = 0;
    if (outRes) *outRes = UpgradeResult::InvalidArgument;
    if (!HasActiveSaveSlot()) return false;

    AcquireSRWLockExclusive(&g_progLock);
    if (!g_activeSaveBound.load(std::memory_order_acquire)) {
        ReleaseSRWLockExclusive(&g_progLock);
        return false;
    }
    if (g_prog.dtMaxRunes <= kMinDtRunes) {
        ReleaseSRWLockExclusive(&g_progLock);
        if (outRes) *outRes = UpgradeResult::NothingToRefund;
        return false;
    }

    int tier = g_prog.dtMaxRunes - kMinDtRunes - 1;
    int32_t refund = (tier >= 0 && tier < kDtExpandTiers) ? std::max<int32_t>(0, g_prog.dtTierPaidCost[tier]) : 0;
    if (tier >= 0 && tier < kDtExpandTiers) {
        g_prog.dtTierPaidCost[tier] = 0;
    }
    g_prog.dtMaxRunes -= 1;
    int64_t newPurp64 = static_cast<int64_t>(g_prog.purpleOrbs) + static_cast<int64_t>(refund);
    g_prog.purpleOrbs = (newPurp64 > 2147483647LL) ? 2147483647 : static_cast<int32_t>(newPurp64);
    uint64_t mutGen = ++g_prog.mutationGen;
    RecordOrbDeltaLocked(0, refund, false, true);
    SyncFastMirrorsLocked();

    int32_t newDtMax  = g_prog.dtMaxRunes;
    int32_t newPurple = g_prog.purpleOrbs;
    ReleaseSRWLockExclusive(&g_progLock);

    SyncDtCapToRuntime(newDtMax, false);
    ScheduleProgressionSave(mutGen, true);
    if (outRefunded) *outRefunded = refund;
    if (outRes) *outRes = UpgradeResult::Ok;
    LogMsg("Refund DT Gauge -> %d/%d runes, refunded +%d Purple Orbs (tier=%d bal=%d curDT=%.2f)",
           static_cast<int>(newDtMax), kMaxDtRunes,
           static_cast<int>(refund), tier, static_cast<int>(newPurple), g_state.dtCurrentRunes);
    return true;
}

bool TryResetAllUpgrades(UpgradeResult* outRes, int64_t* outRedRefunded, int32_t* outPurpleRefunded) {
    if (outRedRefunded) *outRedRefunded = 0;
    if (outPurpleRefunded) *outPurpleRefunded = 0;
    if (outRes) *outRes = UpgradeResult::InvalidArgument;
    if (!HasActiveSaveSlot()) return false;

    AcquireSRWLockExclusive(&g_progLock);
    if (!g_activeSaveBound.load(std::memory_order_acquire)) {
        ReleaseSRWLockExclusive(&g_progLock);
        return false;
    }
    bool hasAny = (g_prog.yamatoDamageLevel > 1) || (g_prog.mirageDamageLevel > 1) ||
                  (g_prog.unlockedSkillsMask != 0u) || (g_prog.dtMaxRunes > kMinDtRunes);
    if (!hasAny) {
        ReleaseSRWLockExclusive(&g_progLock);
        if (outRes) *outRes = UpgradeResult::NothingToRefund;
        return false;
    }

    int64_t redRefund    = ComputeTotalSpentRedLocked();
    int32_t purpleRefund = ComputeTotalSpentPurpleLocked();

    g_prog.redOrbs += redRefund;
    int64_t newPurp64 = static_cast<int64_t>(g_prog.purpleOrbs) + static_cast<int64_t>(purpleRefund);
    g_prog.purpleOrbs = (newPurp64 > 2147483647LL) ? 2147483647 : static_cast<int32_t>(newPurp64);

    g_prog.yamatoDamageLevel  = 1;
    g_prog.mirageDamageLevel  = 1;
    g_prog.unlockedSkillsMask = 0;
    g_prog.dtMaxRunes         = kMinDtRunes;
    for (int i = 0; i < kDtExpandTiers; ++i) {
        g_prog.dtTierPaidCost[i] = 0;
    }
    uint64_t mutGen = ++g_prog.mutationGen;

    RecordOrbDeltaLocked(redRefund, purpleRefund, false, true);
    SyncFastMirrorsLocked();

    int64_t newRed    = g_prog.redOrbs;
    int32_t newPurple = g_prog.purpleOrbs;
    ReleaseSRWLockExclusive(&g_progLock);

    SyncDtCapToRuntime(kMinDtRunes, false);
    ScheduleProgressionSave(mutGen, true);
    if (outRedRefunded) *outRedRefunded = redRefund;
    if (outPurpleRefunded) *outPurpleRefunded = purpleRefund;
    if (outRes) *outRes = UpgradeResult::Ok;
    LogMsg("Reset ALL Upgrades -> Lv.1/Lv.1/0 skills/3 DT runes, refunded +%lld Red +%d Purple (bal=%lld Red, %d Purple, curDT=%.2f)",
           static_cast<long long>(redRefund), static_cast<int>(purpleRefund),
           static_cast<long long>(newRed), static_cast<int>(newPurple), g_state.dtCurrentRunes);
    return true;
}

bool SetPurpleOrbPreset(int preset) {
    if (preset < 0 || preset >= kDtPresetCount) return false;

    uint64_t mutGen = 0;
    AcquireSRWLockExclusive(&g_progLock);
    bool changed = (g_prog.purpleOrbPreset != preset);
    g_prog.purpleOrbPreset = preset; // Never shrinks dtMaxRunes; only affects future tiers
    if (changed) {
        mutGen = ++g_prog.mutationGen;
    }
    int32_t curDtMax = g_prog.dtMaxRunes;
    ReleaseSRWLockExclusive(&g_progLock);

    g_cfg.purpleOrbPreset = preset;
    if (changed) {
        ScheduleProgressionSave(mutGen, true, true, preset);
        LogMsg("PurpleOrbPreset switched -> %d (total=%d, kept DtMaxRunes=%d)",
               preset, static_cast<int>(GetDtPresetTotalCost(preset)), static_cast<int>(curDtMax));
    }
    return true;
}

void AddOrbs(int64_t red, int32_t purple) {
    if (red == 0 && purple == 0 || !HasActiveSaveSlot()) return;

    uint64_t mutGen = 0;
    AcquireSRWLockExclusive(&g_progLock);
    if (!g_activeSaveBound.load(std::memory_order_acquire)) {
        ReleaseSRWLockExclusive(&g_progLock);
        return;
    }
    int64_t oldRed    = g_prog.redOrbs;
    int32_t oldPurple = g_prog.purpleOrbs;

    int64_t newRed    = std::max<int64_t>(0, oldRed + red);
    int64_t newPurp64 = std::max<int64_t>(0, static_cast<int64_t>(oldPurple) + static_cast<int64_t>(purple));
    if (newPurp64 > 2147483647LL) newPurp64 = 2147483647LL;
    int32_t newPurple = static_cast<int32_t>(newPurp64);

    int64_t actualRedDelta    = newRed - oldRed;
    int32_t actualPurpleDelta = newPurple - oldPurple;
    g_prog.redOrbs    = newRed;
    g_prog.purpleOrbs = newPurple;

    if (actualRedDelta != 0 || actualPurpleDelta != 0) {
        mutGen = ++g_prog.mutationGen;
        bool isSpend = (actualRedDelta <= 0 && actualPurpleDelta <= 0);
        RecordOrbDeltaLocked(actualRedDelta, actualPurpleDelta, isSpend, false);
    }
    ReleaseSRWLockExclusive(&g_progLock);

    if (actualRedDelta != 0 || actualPurpleDelta != 0) {
        // Coalesce combat kill orb saves off-thread (1000ms debounce / 3000ms max wait -> 0ms main-thread I/O!)
        ScheduleProgressionSave(mutGen, false);
    }
}

bool PollExternalOrbCommand(bool inGameplayForHud, bool forceImmediate,
                            bool* outHadPurpleGain, bool* outHadAnyGain) {
    if (outHadPurpleGain) *outHadPurpleGain = false;
    if (outHadAnyGain)    *outHadAnyGain    = false;
    if (!HasActiveSaveSlot()) return false;

    ULONGLONG nowMs = GetTickCount64();
    if (!forceImmediate) {
        ULONGLONG prevMs = g_lastExtCmdPollMs.load(std::memory_order_relaxed);
        if (nowMs >= prevMs && (nowMs - prevMs) < 180ULL) return false;
    }

    if (g_inExtCmdPoll.exchange(true, std::memory_order_acquire)) return false;
    ExtPollGuard pollGuard{g_inExtCmdPoll};
    g_lastExtCmdPollMs.store(nowMs, std::memory_order_release);

    char cmdPath[MAX_PATH] = {};
    AcquireSRWLockShared(&g_progLock);
    std::snprintf(cmdPath, sizeof(cmdPath), "%s", g_extCmdPath);
    ReleaseSRWLockShared(&g_progLock);

    if (!cmdPath[0]) {
        AcquireSRWLockExclusive(&g_progLock);
        EnsureProgressionPathLocked();
        std::snprintf(cmdPath, sizeof(cmdPath), "%s", g_extCmdPath);
        ReleaseSRWLockExclusive(&g_progLock);
    }

    WIN32_FILE_ATTRIBUTE_DATA attr{};
    if (!GetFileAttributesExA(cmdPath, GetFileExInfoStandard, &attr) ||
        (attr.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
        return false;
    }

    if (!forceImmediate &&
        attr.ftLastWriteTime.dwHighDateTime == g_lastCmdWriteHi &&
        attr.ftLastWriteTime.dwLowDateTime  == g_lastCmdWriteLo &&
        attr.nFileSizeLow                   == g_lastCmdSizeLow &&
        (g_lastCmdWriteHi != 0 || g_lastCmdWriteLo != 0)) {
        return false;
    }

    ExternalOrbCmd cmd{};
    if (!ParseExternalOrbCmdFile(cmdPath, cmd)) {
        return false;
    }

    constexpr int64_t kMaxRedCap  = 999999999999LL;
    constexpr int64_t kMaxPurpCap = 2147483647LL;

    int64_t actualRedDelta    = 0;
    int32_t actualPurpleDelta = 0;
    int64_t finalRed          = 0;
    int32_t finalPurple       = 0;
    float   oldDtRunes        = g_state.dtCurrentRunes;
    float   newDtRunes        = oldDtRunes;
    int32_t dtCapSnapshot     = kMinDtRunes;

    AcquireSRWLockExclusive(&g_progLock);
    if (!g_activeSaveBound.load(std::memory_order_acquire)) {
        ReleaseSRWLockExclusive(&g_progLock);
        return false;
    }
    g_lastCmdWriteHi = attr.ftLastWriteTime.dwHighDateTime;
    g_lastCmdWriteLo = attr.ftLastWriteTime.dwLowDateTime;
    g_lastCmdSizeLow = attr.nFileSizeLow;

    if (cmd.seq <= g_prog.lastExternalCmdSeq) {
        ReleaseSRWLockExclusive(&g_progLock);
        return false;
    }

    int64_t oldRed    = g_prog.redOrbs;
    int32_t oldPurple = g_prog.purpleOrbs;

    int64_t newRed = oldRed;
    if (cmd.applyRed) {
        if (cmd.isSetAction) {
            newRed = std::max<int64_t>(0, std::min<int64_t>(kMaxRedCap, cmd.redVal));
        } else {
            if (cmd.redVal > 0 && oldRed > kMaxRedCap - cmd.redVal) newRed = kMaxRedCap;
            else if (cmd.redVal < 0 && oldRed + cmd.redVal < 0)     newRed = 0;
            else                                                    newRed = std::min<int64_t>(kMaxRedCap, std::max<int64_t>(0, oldRed + cmd.redVal));
        }
    }

    int64_t newPurp64 = oldPurple;
    if (cmd.applyPurple) {
        if (cmd.isSetAction) {
            newPurp64 = std::max<int64_t>(0, std::min<int64_t>(kMaxPurpCap, cmd.purpleVal));
        } else {
            if (cmd.purpleVal > 0 && static_cast<int64_t>(oldPurple) > kMaxPurpCap - cmd.purpleVal) newPurp64 = kMaxPurpCap;
            else if (cmd.purpleVal < 0 && static_cast<int64_t>(oldPurple) + cmd.purpleVal < 0)     newPurp64 = 0;
            else newPurp64 = std::min<int64_t>(kMaxPurpCap, std::max<int64_t>(0, static_cast<int64_t>(oldPurple) + cmd.purpleVal));
        }
    }
    int32_t newPurple = static_cast<int32_t>(newPurp64);

    actualRedDelta    = newRed - oldRed;
    actualPurpleDelta = newPurple - oldPurple;
    g_prog.redOrbs            = newRed;
    g_prog.purpleOrbs         = newPurple;
    g_prog.lastExternalCmdSeq = cmd.seq;
    uint64_t mutGen           = ++g_prog.mutationGen;
    finalRed                  = newRed;
    finalPurple               = newPurple;
    dtCapSnapshot             = g_prog.dtMaxRunes;

    if (cmd.applyDt) {
        float maxDt = static_cast<float>(std::max(kMinDtRunes, std::min(kMaxDtRunes, dtCapSnapshot)));
        g_cfg.dtMaxRunes = dtCapSnapshot;
        if (cmd.dtFillMax) {
            newDtRunes = maxDt;
        } else if (cmd.isSetAction) {
            newDtRunes = std::max(0.0f, std::min(maxDt, cmd.dtRunesVal));
        } else {
            newDtRunes = std::max(0.0f, std::min(maxDt, oldDtRunes + cmd.dtRunesVal));
        }
        g_state.dtCurrentRunes = newDtRunes;
        if (newDtRunes > oldDtRunes + 1e-4f) {
            g_state.dtFlashTimer = 0.65f;
        }
    }

    if (actualRedDelta != 0 || actualPurpleDelta != 0) {
        bool isSpend = (actualRedDelta <= 0 && actualPurpleDelta <= 0);
        // When applied in gameplay -> lastFromUpgradeUi=false so top-right transient Orb HUD pops cleanly;
        // when applied while paused / in Upgrade UI -> lastFromUpgradeUi=true so header updates silently without unpause ghost!
        RecordOrbDeltaLocked(actualRedDelta, actualPurpleDelta, isSpend, !inGameplayForHud);
    } else {
        g_orbHud.currentRedOrbs    = newRed;
        g_orbHud.currentPurpleOrbs = newPurple;
    }
    ReleaseSRWLockExclusive(&g_progLock);

    ScheduleProgressionSave(mutGen, true);

    if (outHadPurpleGain) {
        *outHadPurpleGain = (actualPurpleDelta > 0);
    }
    if (outHadAnyGain) {
        *outHadAnyGain = (actualRedDelta > 0) || (actualPurpleDelta > 0);
    }

    LogMsg("ExternalOrbCmd applied: Seq=%lld Action=%s Red=%lld(%+lld) Purple=%d(%+d) Dt=%d(%.2f->%.2f/%d) inGameplay=%d",
           static_cast<long long>(cmd.seq),
           cmd.isSetAction ? "set" : "add",
           static_cast<long long>(finalRed),
           static_cast<long long>(actualRedDelta),
           static_cast<int>(finalPurple),
           static_cast<int>(actualPurpleDelta),
           cmd.applyDt ? 1 : 0,
           oldDtRunes,
           newDtRunes,
           static_cast<int>(dtCapSnapshot),
           inGameplayForHud ? 1 : 0);
    return true;
}

} // namespace YamatoProgression
