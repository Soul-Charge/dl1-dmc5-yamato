#include "config.h"
#include <cstdlib>

YamatoConfig       g_cfg;
YamatoRuntimeState g_state;
char               g_gameDir[MAX_PATH] = {};
char               g_modDir[MAX_PATH]  = {};
char               g_iniPath[MAX_PATH] = {};

namespace {

CRITICAL_SECTION g_logCs{};
bool g_logCsReady = false;
char g_logPath[MAX_PATH] = {};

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

} // namespace

void LogInit(const char* gameDir) {
    if (!g_logCsReady) {
        InitializeCriticalSection(&g_logCs);
        g_logCsReady = true;
    }
    std::snprintf(g_gameDir, sizeof(g_gameDir), "%s", gameDir ? gameDir : ".");
    std::snprintf(g_modDir, sizeof(g_modDir), "%s\\mods\\DMC5_Yamato", g_gameDir);
    CreateDirectoryA(g_modDir, nullptr);
    std::snprintf(g_iniPath, sizeof(g_iniPath), "%s\\dmc5_yamato.ini", g_gameDir);
    std::snprintf(g_logPath, sizeof(g_logPath), "%s\\dmc5_yamato.log", g_modDir);

    FILE* fp = std::fopen(g_logPath, "w");
    if (fp) {
        SYSTEMTIME st{};
        GetLocalTime(&st);
        std::fprintf(fp, "=== DL1 x DMC5 Yamato & Mirage Blades Native Log (%04d-%02d-%02d %02d:%02d:%02d) ===\n",
                     st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
        std::fclose(fp);
    }
}

void LogMsg(const char* fmt, ...) {
    if (!g_logCsReady || !g_logPath[0]) return;
    EnterCriticalSection(&g_logCs);
    FILE* fp = std::fopen(g_logPath, "a");
    if (fp) {
        SYSTEMTIME st{};
        GetLocalTime(&st);
        std::fprintf(fp, "[%02d:%02d:%02d.%03d] ", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
        va_list ap;
        va_start(ap, fmt);
        std::vfprintf(fp, fmt, ap);
        va_end(ap);
        std::fprintf(fp, "\n");
        std::fclose(fp);
    }
    LeaveCriticalSection(&g_logCs);
}

void LoadConfig() {
    if (!g_iniPath[0]) return;
    DWORD attr = GetFileAttributesA(g_iniPath);
    bool exists = (attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY));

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

    g_cfg.dtMaxRunes            = ReadIniInt("DevilTrigger", "MaxRunes", 10);
    if (g_cfg.dtMaxRunes < 3) g_cfg.dtMaxRunes = 3;
    if (g_cfg.dtMaxRunes > 10) g_cfg.dtMaxRunes = 10;
    g_cfg.dtInitialRunes        = ReadIniFloat("DevilTrigger", "InitialRunes", 3.0f);
    g_cfg.dtGainHitSlash        = ReadIniFloat("DevilTrigger", "GainHitSlash", 0.08f);
    g_cfg.dtGainHitMirage       = ReadIniFloat("DevilTrigger", "GainHitMirage", 0.04f);
    g_cfg.dtGainPerfectJjc      = ReadIniFloat("DevilTrigger", "GainPerfectJJC", 0.35f);
    g_cfg.dtGainNotoShort       = ReadIniFloat("DevilTrigger", "GainNotoShort", 0.50f);
    g_cfg.dtGainNotoFull        = ReadIniFloat("DevilTrigger", "GainNotoFull", 1.20f);
    g_cfg.dtGainNotoSkill       = ReadIniFloat("DevilTrigger", "GainNotoSkill", 0.85f);

    g_cfg.jcChargeThresholdMs   = ReadIniFloat("JudgementCut", "ChargeThresholdMs", 500.0f);
    g_cfg.jjcMaxChain           = ReadIniInt("JudgementCut", "JjcMaxChain", 3);
    g_cfg.jcBaseDamageMul       = ReadIniFloat("JudgementCut", "NormalDamageMul", 1.10f);
    g_cfg.jjc12DamageMul        = ReadIniFloat("JudgementCut", "Jjc12DamageMul", 3.30f);
    g_cfg.jjc3FinisherDamageMul = ReadIniFloat("JudgementCut", "Jjc3FinisherDamageMul", 3.60f);
    g_cfg.jcNormalRadius        = ReadIniFloat("JudgementCut", "NormalRadius", 2.5f);
    g_cfg.jjc12Radius           = ReadIniFloat("JudgementCut", "Jjc12Radius", 3.0f);
    g_cfg.jjc3Radius            = ReadIniFloat("JudgementCut", "Jjc3Radius", 3.3f);
    g_cfg.jjcFinisherForce      = ReadIniFloat("JudgementCut", "JjcFinisherForce", 195.0f);

    g_cfg.comboA1DamageMul      = ReadIniFloat("YamatoMoves", "ComboA1DamageMul", 0.90f);
    g_cfg.comboA2DamageMul      = ReadIniFloat("YamatoMoves", "ComboA2DamageMul", 1.05f);
    g_cfg.comboA3DamageMul      = ReadIniFloat("YamatoMoves", "ComboA3DamageMul", 1.65f);
    g_cfg.rapidSlashDamageMul   = ReadIniFloat("YamatoMoves", "RapidSlashDamageMul", 1.35f);
    g_cfg.rapidSlashDashDist    = ReadIniFloat("YamatoMoves", "RapidSlashDashDist", 6.8f);
    g_cfg.upperSlashDamageMul   = ReadIniFloat("YamatoMoves", "UpperSlashDamageMul", 1.30f);
    g_cfg.voidSlashDamageMul    = ReadIniFloat("YamatoMoves", "VoidSlashDamageMul", 1.40f);
    g_cfg.voidSlashSlowSec      = ReadIniFloat("YamatoMoves", "VoidSlashSlowSec", 3.2f);
    g_cfg.aerialCleaveDamageMul = ReadIniFloat("YamatoMoves", "AerialCleaveDamageMul", 1.55f);

    g_cfg.lockOnMaxRange        = ReadIniFloat("LockOn", "MaxRange", 25.0f);
    g_cfg.lockOnBreakRange      = ReadIniFloat("LockOn", "BreakRange", 28.0f);

    g_cfg.mirageFixedDamage     = ReadIniFloat("MirageBlades", "FixedDamage", 360.0f);
    g_cfg.mirageScaleWithResonance = ReadIniInt("MirageBlades", "ScaleWithResonance", 0) != 0;
    g_cfg.mirageWallStickSec    = ReadIniFloat("MirageBlades", "WallStickSec", 2.0f);
    g_cfg.mirageEnemyStickSec   = ReadIniFloat("MirageBlades", "EnemyStickSec", 3.5f);
    g_cfg.mirageProjectileSpeed = ReadIniFloat("MirageBlades", "ProjectileSpeed", 46.0f);
    g_cfg.mirageHoldThresholdMs = ReadIniFloat("MirageBlades", "HoldThresholdMs", 320.0f);
    g_cfg.spiralRadius          = ReadIniFloat("MirageBlades", "SpiralRadius", 1.42f);
    g_cfg.spiralDurationSec     = ReadIniFloat("MirageBlades", "SpiralDurationSec", 9.0f);
    g_cfg.spiralHitsPerBlade    = ReadIniInt("MirageBlades", "SpiralHitsPerBlade", 3);
    g_cfg.stormRingRadius       = ReadIniFloat("MirageBlades", "StormRingRadius", 1.90f);
    g_cfg.stormHoverSec         = ReadIniFloat("MirageBlades", "StormHoverSec", 0.52f);
    g_cfg.stormLaunchForce      = ReadIniFloat("MirageBlades", "StormLaunchForce", 220.0f);
    g_cfg.heavyRainHeight       = ReadIniFloat("MirageBlades", "HeavyRainHeight", 5.5f);
    g_cfg.heavyRainRadius       = ReadIniFloat("MirageBlades", "HeavyRainRadius", 2.8f);
    g_cfg.heavyRainPinSec       = ReadIniFloat("MirageBlades", "HeavyRainPinSec", 2.8f);

    g_cfg.yamatoResonanceDmg    = ReadIniFloat("Resonance", "YamatoResonanceDmg", 0.0f);

    ReloadShrineConfig();

    int dbgPreset = ReadIniInt("Debug", "EnableTestPresetPlayback", -1);
    if (dbgPreset < 0) dbgPreset = ReadIniInt("UI", "EnableTestPresetPlayback", 0);
    g_cfg.enableTestPresetPlayback = (dbgPreset != 0);

    g_state.dtCurrentRunes = g_cfg.dtInitialRunes;
    if (g_state.dtCurrentRunes > static_cast<float>(g_cfg.dtMaxRunes)) {
        g_state.dtCurrentRunes = static_cast<float>(g_cfg.dtMaxRunes);
    }

    if (!exists) {
        SaveConfig();
    } else if (ReadIniInt("Shrine", "Enabled", -1) < 0) {
        // Non-destructively populate [Shrine] defaults for users upgrading from older INI
        WriteShrineSection();
    }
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

    WriteIniInt("DevilTrigger", "MaxRunes", g_cfg.dtMaxRunes);
    WriteIniFloat("DevilTrigger", "InitialRunes", g_cfg.dtInitialRunes);
    WriteIniFloat("DevilTrigger", "GainHitSlash", g_cfg.dtGainHitSlash);
    WriteIniFloat("DevilTrigger", "GainHitMirage", g_cfg.dtGainHitMirage);
    WriteIniFloat("DevilTrigger", "GainPerfectJJC", g_cfg.dtGainPerfectJjc);
    WriteIniFloat("DevilTrigger", "GainNotoShort", g_cfg.dtGainNotoShort);
    WriteIniFloat("DevilTrigger", "GainNotoFull", g_cfg.dtGainNotoFull);
    WriteIniFloat("DevilTrigger", "GainNotoSkill", g_cfg.dtGainNotoSkill);

    WriteIniFloat("JudgementCut", "ChargeThresholdMs", g_cfg.jcChargeThresholdMs);
    WriteIniInt("JudgementCut", "JjcMaxChain", g_cfg.jjcMaxChain);
    WriteIniFloat("JudgementCut", "NormalDamageMul", g_cfg.jcBaseDamageMul);
    WriteIniFloat("JudgementCut", "Jjc12DamageMul", g_cfg.jjc12DamageMul);
    WriteIniFloat("JudgementCut", "Jjc3FinisherDamageMul", g_cfg.jjc3FinisherDamageMul);
    WriteIniFloat("JudgementCut", "NormalRadius", g_cfg.jcNormalRadius);
    WriteIniFloat("JudgementCut", "Jjc12Radius", g_cfg.jjc12Radius);
    WriteIniFloat("JudgementCut", "Jjc3Radius", g_cfg.jjc3Radius);
    WriteIniFloat("JudgementCut", "JjcFinisherForce", g_cfg.jjcFinisherForce);

    WriteIniFloat("YamatoMoves", "ComboA1DamageMul", g_cfg.comboA1DamageMul);
    WriteIniFloat("YamatoMoves", "ComboA2DamageMul", g_cfg.comboA2DamageMul);
    WriteIniFloat("YamatoMoves", "ComboA3DamageMul", g_cfg.comboA3DamageMul);
    WriteIniFloat("YamatoMoves", "RapidSlashDamageMul", g_cfg.rapidSlashDamageMul);
    WriteIniFloat("YamatoMoves", "RapidSlashDashDist", g_cfg.rapidSlashDashDist);
    WriteIniFloat("YamatoMoves", "UpperSlashDamageMul", g_cfg.upperSlashDamageMul);
    WriteIniFloat("YamatoMoves", "VoidSlashDamageMul", g_cfg.voidSlashDamageMul);
    WriteIniFloat("YamatoMoves", "VoidSlashSlowSec", g_cfg.voidSlashSlowSec);
    WriteIniFloat("YamatoMoves", "AerialCleaveDamageMul", g_cfg.aerialCleaveDamageMul);

    WriteIniFloat("LockOn", "MaxRange", g_cfg.lockOnMaxRange);
    WriteIniFloat("LockOn", "BreakRange", g_cfg.lockOnBreakRange);

    WriteIniFloat("MirageBlades", "FixedDamage", g_cfg.mirageFixedDamage);
    WriteIniInt("MirageBlades", "ScaleWithResonance", g_cfg.mirageScaleWithResonance ? 1 : 0);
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

    WriteIniFloat("Resonance", "YamatoResonanceDmg", g_cfg.yamatoResonanceDmg);
    WriteShrineSection();
    WriteIniInt("Debug", "EnableTestPresetPlayback", g_cfg.enableTestPresetPlayback ? 1 : 0);
}

void SetStatusToast(const char* msg, ULONGLONG durMs) {
    if (!msg) return;
    std::snprintf(g_state.statusMsg, sizeof(g_state.statusMsg), "%s", msg);
    g_state.statusMsgUntilMs = GetTickCount64() + durMs;
}
