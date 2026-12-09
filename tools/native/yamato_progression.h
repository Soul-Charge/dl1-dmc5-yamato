#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <cstddef>
#include <cstdint>

namespace YamatoProgression {

// =========================================================================
// Locked Progression Constants & Tables (2026-12-06 Design Spec)
// =========================================================================
inline constexpr int kMaxSurvivorLevel = 25;
inline constexpr int kMaxDamageLevel   = 12;
inline constexpr int kMinDtRunes       = 3;
inline constexpr int kMaxDtRunes       = 10;
inline constexpr int kDtExpandTiers    = kMaxDtRunes - kMinDtRunes; // 7 tiers (3->4 .. 9->10)
inline constexpr int kDtPresetCount    = 3;
inline constexpr int kMirageSkillCount = 4;   // Mirage Blade family ONLY (index 0..3 / mask bit 0..3)
// Total number of skill-tree unlockable entries across ALL categories.
// kMirageSkillCount (4) covers the "幻影剑招式" category ONLY; index 4 belongs to the
// "其他" (Other) category (Spatial Portal) and MUST NOT be listed under the Mirage category.
inline constexpr int kTotalSkillCount   = 5;

enum MirageSkillIndex : int32_t {
    kSkillSpiral     = 0, // Hold RMB (1 DT)         — 环形幻剑阵 (Spiral Blades)
    kSkillBlistering = 1, // Shift + W + RMB (1 DT)  — 急袭幻剑阵 (Blistering Blades)
    kSkillStorm      = 2, // Shift + S + RMB (1 DT)  — 怒风幻剑阵 (Storm Blades)
    kSkillHeavyRain  = 3, // Shift + S->W + RMB (1 DT) — 暴雨幻剑阵 (Heavy Rain Blades)
};

// Skills OUTSIDE the Mirage Blade family (own index space + own mask bit).
enum PortalSkillIndex : int32_t {
    kSkillYamatoPortal = 4, // Hold X 3s with Yamato -> open spatial portal -> teleport to map marker
};

inline constexpr uint32_t kSkillBitSpiral     = (1u << 0);
inline constexpr uint32_t kSkillBitBlistering = (1u << 1);
inline constexpr uint32_t kSkillBitStorm      = (1u << 2);
inline constexpr uint32_t kSkillBitHeavyRain  = (1u << 3);
inline constexpr uint32_t kSkillBitPortal     = (1u << 4); // Spatial Portal ("其他" category)
inline constexpr uint32_t kMirageSkillMaskAll = 0x0Fu;     // Mirage family bits only (0..3) — FROZEN for save compatibility
inline constexpr uint32_t kSkillMaskAll       = 0x1Fu;     // All unlockable skill bits (0..4)

// Survivor Level (StatusLevel 1..25) Red Orb global multiplier:
// Mul(L) = 1.0 + 11.0 * ((L - 1) / 24)^2, locked 2-decimal lookup table (1.00x .. 12.00x)
inline constexpr double kSurvivorOrbMul[kMaxSurvivorLevel] = {
    1.00, 1.02, 1.08, 1.17, 1.31, 1.48, 1.69, 1.94, 2.22, 2.55,
    2.91, 3.31, 3.75, 4.23, 4.74, 5.30, 5.89, 6.52, 7.19, 7.89,
    8.64, 9.42, 10.24, 11.10, 12.00
};

// Yamato Body Damage: 12 tiers (Lv.1..12), total cost = 2,600,000 Red Orbs
inline constexpr float kBodyDmg[kMaxDamageLevel] = {
    35.0f, 60.0f, 105.0f, 185.0f, 320.0f, 560.0f,
    980.0f, 1650.0f, 2700.0f, 4000.0f, 5400.0f, 9000.0f
};
// kBodyCost[lv - 1] = Red Orbs required to upgrade from (lv - 1) -> lv (kBodyCost[0] = 0 for initial Lv.1)
inline constexpr int64_t kBodyCost[kMaxDamageLevel] = {
    0, 800, 2200, 6000, 15000, 36000,
    75000, 145000, 270000, 400000, 650000, 1000000
};

// Mirage Blade Base Damage (M): 12 tiers (Lv.1..12), total cost = 1,950,000 Red Orbs
inline constexpr float kMirageDmg[kMaxDamageLevel] = {
    4.0f, 6.0f, 10.0f, 18.0f, 30.0f, 52.0f,
    90.0f, 150.0f, 240.0f, 350.0f, 470.0f, 750.0f
};
// kMirageCost[lv - 1] = Red Orbs required to upgrade from (lv - 1) -> lv (kMirageCost[0] = 0 for initial Lv.1)
inline constexpr int64_t kMirageCost[kMaxDamageLevel] = {
    0, 600, 1900, 4500, 11000, 27000,
    55000, 110000, 210000, 300000, 480000, 750000
};

// Mirage Blade 1-DT Skill Unlock Costs (total = 150,000 Red Orbs)
inline constexpr int64_t kSkillUnlockCost[kMirageSkillCount] = {
    3000,   // [0] Spiral Blades
    12000,  // [1] Blistering Blades
    35000,  // [2] Storm Blades
    100000  // [3] Heavy Rain Blades
};

// Spatial Portal (空间传送门) unlock price: 500,000 Red Orbs (one-off, "其他" category)
inline constexpr int64_t kPortalUnlockCost = 500000;

// Mirage Blade Multipliers relative to single-shot base damage M
inline constexpr float kMirageNormalDmgMul = 1.0f;
inline constexpr float kMirageSkillDmgMul[kMirageSkillCount] = {
    1.8f,   // [0] Spiral Blades (per hit, up to 6x3=18 hits -> 32.4x M)
    4.0f,   // [1] Blistering Blades (per blade, 8 symmetric blades -> 32.0x M)
    3.5f,   // [2] Storm Blades (per blade, 6 blades -> 21.0x M)
    2.0f    // [3] Heavy Rain Blades (per blade, 17 blades)
};

// Purple Orb DT Gauge Expansion Costs: Preset 0=55, Preset 1=80 (default), Preset 2=125
// Column index tier = (currentDtMaxRunes - 3), 0..6 for 3->4 through 9->10
inline constexpr int32_t kDtExpandCost[kDtPresetCount][kDtExpandTiers] = {
    { 2, 3,  5,  8, 10, 12, 15 }, // Preset 0: Steady / 稳健档 (total 55)
    { 2, 4,  6, 10, 14, 20, 24 }, // Preset 1: Standard / 耐玩档 (total 80, default)
    { 3, 5, 10, 15, 22, 30, 40 }  // Preset 2: Hardcore / 长线硬核档 (total 125)
};
inline constexpr int32_t kDtPresetTotalCost[kDtPresetCount] = { 55, 80, 125 };

// Enemy orb drop classification matching Section 3.3 & 3.4 of the spec
enum class EnemyOrbCategory : int32_t {
    Unknown = 0,
    BiterLow,          // Low-tier Biter (MaxHP < 500): 25 Red
    BiterHigh,         // Police / Military / High-tier Biter (MaxHP >= 500): 40 Red
    Bomber,            // Bomber / Suicider: 60 Red
    Viral,             // Viral: 75 Red
    Screamer,          // Screamer: 80 Red
    Human,             // Rais bandit melee / gunman (HMF): 90 Red
    Toad,              // Toad / Spitter: 100 Red
    HumanElite,        // Rais leader / armored human: 180 Red
    Bolter,            // Bolter: 250 Red
    GoonNormal,        // Normal Goon: 350 Red
    GoonHigh,          // High-tier Goon: 500 Red
    Volatile,          // Normal Volatile: 600 Red
    DemolisherNormal,  // Normal Demolisher (armored): 1000 Red + 1 Purple
    AlphaVolatile,     // Alpha Volatile: 1500 Red
    DemolisherElite,   // Elite Demolisher (Sgt Deathrow / Arena / High-HP armored): 2000 Red + 2 Purple
    DemolisherFreak,   // Giant / Freak Demolisher (Holler / Behemoth armored): 2000 Red + 3 Purple
    StoryBoss          // Story / Bounty Boss (non-Demolisher e.g. Tahir): 2000 Red
};

struct EnemyOrbBaseReward {
    int32_t baseRedOrbs    = 0;
    int32_t basePurpleOrbs = 0; // Never multiplied by Survivor Level!
};

enum class UpgradeResult : int32_t {
    Ok = 0,
    AlreadyMaxOrUnlocked,
    InsufficientRedOrbs,
    InsufficientPurpleOrbs,
    InvalidArgument,
    NothingToRefund
};

struct ProgressionSnapshot {
    int64_t  redOrbs              = 0;
    int32_t  purpleOrbs           = 0;
    int32_t  yamatoDamageLevel    = 1;     // 1..12
    int32_t  mirageDamageLevel    = 1;     // 1..12
    uint32_t unlockedSkillsMask   = 0;     // bit0=Spiral, bit1=Blistering, bit2=Storm, bit3=HeavyRain, bit4=Portal
    int32_t  dtMaxRunes           = 3;     // 3..10
    int32_t  purpleOrbPreset      = 1;     // 0=55, 1=80 (default), 2=125
    int32_t  dtTierPaidCost[kDtExpandTiers] = {}; // Exact paid Purple Orbs per bought tier 0..6 (anti-exploit)

    // Convenience derived values for UI/HUD rendering (consistent with raw fields above)
    float    currentBodyDamage    = 35.0f;
    float    nextBodyDamage       = 60.0f; // equals currentBodyDamage at max level
    int64_t  nextBodyCost         = 800;   // 0 at max level
    float    currentMirageDamage  = 4.0f;
    float    nextMirageDamage     = 6.0f; // equals currentMirageDamage at max level
    int64_t  nextMirageCost       = 600;   // 0 at max level
    int32_t  nextDtExpandCost     = 2;     // 0 at max (10 runes)
    int32_t  unlockedSkillCount   = 0;     // 0..4 (Mirage family ONLY — the Spatial Portal is NOT counted here)
    bool     portalUnlocked       = false; // Spatial Portal unlocked (bit4 of unlockedSkillsMask)
    int64_t  lastPortalRefundCost = 0;     // kPortalUnlockCost (500,000) when unlocked, else 0

    // Exact refund preview values (100% immune to preset-switch exploits)
    int64_t  totalSpentRedOrbs    = 0;     // Sum of all currently invested Red Orbs (body + mirage + skills)
    int32_t  totalSpentPurpleOrbs = 0;     // Sum of dtTierPaidCost[0..dtMaxRunes-4]
    int64_t  lastBodyRefundCost   = 0;     // 0 if Lv.1, else kBodyCost[yamatoDamageLevel - 1]
    int64_t  lastMirageRefundCost = 0;     // 0 if Lv.1, else kMirageCost[mirageDamageLevel - 1]
    int32_t  lastDtRefundCost     = 0;     // 0 if 3 runes, else dtTierPaidCost[dtMaxRunes - 4]
    bool     hasAnyUpgrade        = false; // True if any level > 1, skill unlocked, or dtMaxRunes > 3
    int64_t  lastExternalCmdSeq   = 0;     // Highest Seq executed from yamato_orb_cmd.ini
};

// Monotonic transient HUD notification snapshot (read safely from DX11 Present thread)
struct OrbHudEventState {
    uint64_t  changeSeq         = 0;     // Monotonic seq incremented on every orb delta (gain, spend, or refund)
    uint64_t  gainSeq           = 0;     // Monotonic seq incremented strictly on gameplay orb drops/gains (NEVER on refunds!)
    int64_t   currentRedOrbs    = 0;
    int32_t   currentPurpleOrbs = 0;
    int64_t   lastRedDelta      = 0;     // Signed delta of last mutation (+gain/+refund / -spend)
    int32_t   lastPurpleDelta   = 0;     // Signed delta of last mutation (+gain/+refund / -spend)
    int64_t   totalRedGained    = 0;     // Cumulative monotonic gameplay gained red orbs (unchanged on refunds)
    int64_t   totalPurpleGained = 0;     // Cumulative monotonic gameplay gained purple orbs (unchanged on refunds)
    int64_t   totalRedSpent     = 0;     // Cumulative net spent red orbs
    int64_t   totalPurpleSpent  = 0;     // Cumulative net spent purple orbs
    bool      redChanged        = false; // True if last mutation changed RedOrbs
    bool      purpleChanged     = false; // True if last mutation changed PurpleOrbs
    bool      lastWasSpend      = false; // True if last mutation was an upgrade purchase
    bool      lastFromUpgradeUi = false; // True if last mutation was an Upgrade UI purchase, undo, or full reset (never pop gameplay HUD!)
    ULONGLONG lastChangeTickMs  = 0;     // GetTickCount64() timestamp of last mutation
};

// =========================================================================
// Pure Lookup Helpers
// =========================================================================
EnemyOrbBaseReward GetBaseRewardForCategory(EnemyOrbCategory cat);
double   GetSurvivorOrbMultiplier(int statusLevel);
int64_t  ComputeScaledRedOrbs(int32_t baseRedOrbs, int statusLevel);
float    GetBodyDamageForLevel(int level);
int64_t  GetBodyUpgradeCostForNextLevel(int currentLevel);
float    GetMirageDamageForLevel(int level);
int64_t  GetMirageUpgradeCostForNextLevel(int currentLevel);
int64_t  GetSkillUnlockCost(int idx);
float    GetMirageSkillDamageMul(int idx);
int32_t  GetDtExpandCostForNextRune(int currentMaxRunes, int preset);
int32_t  GetDtPresetTotalCost(int preset);
const char* GetSkillDisplayNameEn(int idx);
const char* GetSkillDisplayNameZh(int idx);

// =========================================================================
// Save-Slot Scoped Persistence (per-save isolation, 2026-12)
// =========================================================================
// Progression is stored per active save slot at:
//   <gameDir>\mods\DMC5_Yamato\saves\<save_key>.ini
// The legacy global <gameDir>\mods\DMC5_Yamato\yamato_progression.ini is NOT read
// and NOT written anymore (dropped on purpose; every save slot starts fresh).
// While no save slot is bound, all mutations are no-ops and no file is written.
bool                SetActiveSaveSlot(const char* saveKey); // switch (flushes old slot first)
void                ClearActiveSaveSlot();                  // unbind (flushes old slot first)
bool                HasActiveSaveSlot();
const char*         GetActiveSaveSlotKey();                  // "" when unbound
// Canonical save-key normalization shared with the engine-side save-slot probe:
//   raw path/name -> basename -> strip trailing ".sav" (case-insensitive)
//                 -> lowercase -> keep only [a-z0-9_-] (everything else -> '_')
// Returns false when the normalized key would be empty.
bool                NormalizeSaveSlotKey(const char* rawKey, char* outKey, size_t outCap);

// =========================================================================
//Thread-Safe Persistence, Query & Mutation API
// =========================================================================
const char*         GetProgressionFilePath();                // active slot file path ("" when unbound)
const char*         GetExternalOrbCmdFilePath();
bool                LoadProgression();                       // startup init only (no slot, no legacy file)
bool                SaveProgressionAtomic();
void                FlushPendingAsync();
void                FlushAndShutdown(bool isProcessDetach);
bool                PollExternalOrbCommand(bool inGameplayForHud, bool forceImmediate = false,
                                           bool* outHadPurpleGain = nullptr, bool* outHadAnyGain = nullptr);

ProgressionSnapshot GetProgressionSnapshot();
OrbHudEventState    GetOrbHudEventState();

// Lock-free fast getters for combat hot paths
float    GetCurrentBodyDamage();
float    GetCurrentMirageBaseDamage();
int32_t  GetCurrentDtMaxRunes();
bool     IsSkillUnlocked(int idx); // Mirage family only (idx 0..kMirageSkillCount-1)

// Spatial Portal ("其他" category) — one-off unlock for 500,000 Red Orbs.
// The unlock state lives in bit4 (kSkillBitPortal) of unlockedSkillsMask, so it is
// persisted through the very same "UnlockedSkillsMask" INI key (save-slot compatible:
// legacy saves simply have bit4 = 0 => portal locked).
bool     IsPortalUnlocked();                       // lock-free read of g_fastSkillMask bit4
int64_t  GetPortalUnlockCost();                    // kPortalUnlockCost (500,000)
// Primary API: the UpgradeResult is returned directly.
UpgradeResult TryUnlockPortal();                   // spends 500,000 Red Orbs, sets bit4, persists
UpgradeResult TryRefundPortal();                   // refunds 500,000 Red Orbs, clears bit4, persists
// Out-param compatibility overloads (identical semantics). The FIRST parameter has NO
// default value, so the zero-argument overloads above stay unambiguous.
bool     TryUnlockPortal(UpgradeResult* outResult, int64_t* outDeficit = nullptr);
bool     TryRefundPortal(UpgradeResult* outRes, int64_t* outRefunded = nullptr);

// Atomic purchase / mutation methods (thread-safe, immediately persist atomically on success)
bool TryUpgradeBodyDamage(UpgradeResult* outResult = nullptr, int64_t* outDeficit = nullptr);
bool TryUpgradeMirageDamage(UpgradeResult* outResult = nullptr, int64_t* outDeficit = nullptr);
bool TryUnlockMirageSkill(int idx, UpgradeResult* outResult = nullptr, int64_t* outDeficit = nullptr);
bool TryExpandDtGauge(UpgradeResult* outResult = nullptr, int32_t* outDeficit = nullptr);

// Per-item undo (single step / single skill) & full reset (zero-exploit exact refunds, atomic save)
bool TryRefundBodyDamage(UpgradeResult* outRes = nullptr, int64_t* outRefunded = nullptr);
bool TryRefundMirageDamage(UpgradeResult* outRes = nullptr, int64_t* outRefunded = nullptr);
bool TryRefundMirageSkill(int skillIdx, UpgradeResult* outRes = nullptr, int64_t* outRefunded = nullptr);
bool TryRefundDtGauge(UpgradeResult* outRes = nullptr, int32_t* outRefunded = nullptr);
bool TryResetAllUpgrades(UpgradeResult* outRes = nullptr, int64_t* outRedRefunded = nullptr, int32_t* outPurpleRefunded = nullptr);

// Switches Purple Orb preset (0=55, 1=80, 2=125). Only affects future DT tiers; never shrinks DtMaxRunes or alters dtTierPaidCost.
bool SetPurpleOrbPreset(int preset);

// Awards (or adjusts) Red and/or Purple Orbs, updates OrbHudEventState, and triggers atomic save.
void AddOrbs(int64_t red, int32_t purple);

} // namespace YamatoProgression
