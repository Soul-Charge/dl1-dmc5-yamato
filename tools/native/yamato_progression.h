#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
// SRWLOCK / GetTickCount64 / SleepConditionVariableSRW require Vista+ targets.
// The build system already passes -D_WIN32_WINNT=0x0601; these guards keep a
// standalone `g++ -fsyntax-only` of this translation unit self-contained.
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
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
inline constexpr int kMaxBlueHpLevel   = 10;
inline constexpr float kBlueHpPerLevel = 30.0f;
inline constexpr int kBluePresetCount  = 3;
inline constexpr int kVolatilePurplePity = 3;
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

// Yamato Body Damage: 12 tiers (Lv.1..12)
inline constexpr float kBodyDmg[kMaxDamageLevel] = {
    30.0f, 48.0f, 75.0f, 115.0f, 175.0f, 270.0f,
    420.0f, 660.0f, 1050.0f, 1700.0f, 4000.0f, 10000.0f
};

// Mirage Blade Base Damage (M): 12 tiers (Lv.1..12)
inline constexpr float kMirageDmg[kMaxDamageLevel] = {
    3.0f, 5.0f, 8.0f, 12.0f, 18.0f, 28.0f,
    43.0f, 66.0f, 105.0f, 165.0f, 360.0f, 800.0f
};
// Prices indexed by destination level minus one, or by zero-based skill index.
struct RedPrices {
    int64_t body[kMaxDamageLevel];
    int64_t mirage[kMaxDamageLevel];
    int64_t skill[kMirageSkillCount];
};

inline constexpr RedPrices kStandardRed = {
    {0, 2500, 5500, 5500, 8500, 14000, 21000, 32000, 50000, 90000, 540000, 1300000},
    {0, 1800, 3000, 4000, 6500, 10000, 15000, 23000, 36000, 60000, 420000, 1000000},
    {2500, 2500, 8000, 15000}
};
inline constexpr RedPrices kHardcoreRed = {
    {0, 2500, 5500, 10000, 18000, 28000, 42000, 54000, 80000, 120000, 540000, 1300000},
    {0, 1800, 4200, 7500, 13500, 21000, 30000, 42000, 60000, 80000, 420000, 1000000},
    {2500, 7500, 18000, 32000}
};
constexpr RedPrices SteadyPrices() {
    auto prices = kStandardRed;
    for (int i = 3; i < 10; ++i) prices.body[i] = prices.body[i] * 4 / 5;
    for (int i = 2; i < 10; ++i) prices.mirage[i] = prices.mirage[i] * 4 / 5;
    for (int i = 1; i < kMirageSkillCount; ++i) prices.skill[i] = prices.skill[i] * 4 / 5;
    return prices;
}
inline constexpr RedPrices kSteadyRed = SteadyPrices();
constexpr const RedPrices& RedPricesFor(int preset) {
    return preset == 0 ? kSteadyRed : preset == 2 ? kHardcoreRed : kStandardRed;
}

// Two bits per purchase. Zero means Standard, including saves without this field.
// A refunded slot is ignored until the next purchase overwrites it.
struct RedPurchases {
    int64_t bits = 0;
    static constexpr int body = 0, mirage = kMaxDamageLevel, skill = 2 * kMaxDamageLevel;
    static_assert(2 * (skill + kMirageSkillCount) < 63);
    void record(int slot, int preset) {
        const int shift = 2 * slot;
        const int64_t code = preset == 0 ? 1 : preset == 2 ? 2 : 0;
        bits = (bits & ~(3LL << shift)) | (code << shift);
    }
    const RedPrices& paid(int slot) const {
        const int code = (bits >> (2 * slot)) & 3;
        return RedPricesFor(code == 1 ? 0 : code == 2 ? 2 : 1);
    }
    int64_t bodyCost(int i) const { return paid(body + i).body[i]; }
    int64_t mirageCost(int i) const { return paid(mirage + i).mirage[i]; }
    int64_t skillCost(int i) const { return paid(skill + i).skill[i]; }
};

// Spatial Portal (空间传送门) unlock price (one-off, "其他" category)
inline constexpr int64_t kPortalUnlockCost = 400000;

// Mirage Blade Multipliers relative to single-shot base damage M
inline constexpr float kMirageNormalDmgMul = 1.0f;
inline constexpr float kMirageSkillDmgMul[kMirageSkillCount] = {
    1.1f, 8.5f, 3.5f, 2.0f
};

// Purple Orb DT Gauge Expansion Costs: three installer presets
// Column index tier = (currentDtMaxRunes - 3), 0..6 for 3->4 through 9->10
inline constexpr int32_t kDtExpandCost[kDtPresetCount][kDtExpandTiers] = {
    { 1, 1, 1, 2, 2,  3,  4 },
    { 1, 1, 2, 2, 3,  4,  5 },
    { 2, 3, 4, 5, 7, 10, 14 }
};
inline constexpr int32_t kDtPresetTotalCost[kDtPresetCount] = { 14, 18, 45 };

// Blue Orb max-HP expansion: index is the tier being purchased (0 -> 1 .. 9 -> 10).
inline constexpr int32_t kBlueExpandCost[kBluePresetCount][kMaxBlueHpLevel] = {
    { 1, 2, 3,  5,  8, 11, 15, 20, 25,  30 }, // Preset 0: 稳健档 (合计 120)
    { 1, 2, 4,  8, 12, 18, 25, 32, 42,  56 }, // Preset 1: 耐玩档 (合计 200，默认)
    { 1, 3, 6, 10, 16, 24, 35, 50, 75, 100 }  // Preset 2: 硬核档 (合计 320)
};
inline constexpr int32_t kBluePresetTotalCost[kBluePresetCount] = { 120, 200, 320 };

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
    int32_t baseBlueOrbs   = 0; // Never multiplied by enemy scaling!
};

enum class UpgradeResult : int32_t {
    Ok = 0,
    AlreadyMaxOrUnlocked,
    InsufficientRedOrbs,
    InsufficientPurpleOrbs,
    InsufficientBlueOrbs,
    InvalidArgument,
    NothingToRefund
};

struct ProgressionSnapshot {
    RedPurchases redPaid;
    int64_t  redOrbs              = 0;
    int32_t  purpleOrbs           = 0;
    int32_t  blueOrbs             = 0;
    int32_t  yamatoDamageLevel    = 1;     // 1..12
    int32_t  mirageDamageLevel    = 1;     // 1..12
    uint32_t unlockedSkillsMask   = 0;     // bit0=Spiral, bit1=Blistering, bit2=Storm, bit3=HeavyRain, bit4=Portal
    int32_t  dtMaxRunes           = 3;     // 3..10
    int32_t  purpleOrbPreset      = 1;     // 0..2
    int32_t  dtTierPaidCost[kDtExpandTiers] = {}; // Exact paid Purple Orbs per bought tier 0..6 (anti-exploit)
    int32_t  blueHpLevel          = 0;     // 0..10
    int32_t  blueOrbPreset        = 1;     // 0..2
    int32_t  blueTierPaidCost[kMaxBlueHpLevel] = {}; // Exact paid Blue Orbs per bought tier
    int32_t  volatilePityCount    = 0;     // 0..kVolatilePurplePity-1

    // Convenience derived values for UI/HUD rendering (consistent with raw fields above)
    float    currentBodyDamage    = 30.0f;
    float    nextBodyDamage       = 48.0f; // equals currentBodyDamage at max level
    int64_t  nextBodyCost         = 2500;  // 0 at max level
    float    currentMirageDamage  = 3.0f;
    float    nextMirageDamage     = 5.0f; // equals currentMirageDamage at max level
    int64_t  nextMirageCost       = 1800;  // 0 at max level
    int32_t  nextDtExpandCost     = 1;     // 0 at max (10 runes)
    float    currentBlueBonusHp   = 0.0f;
    int32_t  nextBlueExpandCost   = 1;     // 0 at max (level 10)
    int32_t  unlockedSkillCount   = 0;     // 0..4 (Mirage family ONLY — the Spatial Portal is NOT counted here)
    bool     portalUnlocked       = false; // Spatial Portal unlocked (bit4 of unlockedSkillsMask)
    int64_t  lastPortalRefundCost = 0;     // kPortalUnlockCost when unlocked, else 0

    // Exact refund preview values (100% immune to preset-switch exploits)
    int64_t  totalSpentRedOrbs    = 0;     // Sum of all currently invested Red Orbs (body + mirage + skills)
    int32_t  totalSpentPurpleOrbs = 0;     // Sum of dtTierPaidCost[0..dtMaxRunes-4]
    int32_t  totalSpentBlueOrbs   = 0;     // Sum of blueTierPaidCost[0..blueHpLevel-1]
    int64_t  lastBodyRefundCost   = 0;     // 0 if Lv.1, else price paid
    int64_t  lastMirageRefundCost = 0;     // 0 if Lv.1, else price paid
    int32_t  lastDtRefundCost     = 0;     // 0 if 3 runes, else dtTierPaidCost[dtMaxRunes - 4]
    int32_t  lastBlueRefundCost   = 0;     // 0 at level 0, else exact last paid Blue Orb cost
    bool     hasAnyUpgrade        = false; // Includes blueHpLevel > 0
    int64_t  lastExternalCmdSeq   = 0;     // Highest Seq executed from yamato_orb_cmd.ini
};

// Monotonic transient HUD notification snapshot (read safely from DX11 Present thread)
struct OrbHudEventState {
    uint64_t  changeSeq         = 0;     // Monotonic seq incremented on every orb delta (gain, spend, or refund)
    uint64_t  gainSeq           = 0;     // Monotonic seq incremented strictly on gameplay orb drops/gains (NEVER on refunds!)
    int64_t   currentRedOrbs    = 0;
    int32_t   currentPurpleOrbs = 0;
    int32_t   currentBlueOrbs   = 0;
    int64_t   lastRedDelta      = 0;     // Signed delta of last mutation (+gain/+refund / -spend)
    int32_t   lastPurpleDelta   = 0;     // Signed delta of last mutation (+gain/+refund / -spend)
    int32_t   lastBlueDelta     = 0;
    int64_t   totalRedGained    = 0;     // Cumulative monotonic gameplay gained red orbs (unchanged on refunds)
    int64_t   totalPurpleGained = 0;     // Cumulative monotonic gameplay gained purple orbs (unchanged on refunds)
    int64_t   totalBlueGained   = 0;
    int64_t   totalRedSpent     = 0;     // Cumulative net spent red orbs
    int64_t   totalPurpleSpent  = 0;     // Cumulative net spent purple orbs
    int64_t   totalBlueSpent    = 0;
    bool      redChanged        = false; // True if last mutation changed RedOrbs
    bool      purpleChanged     = false; // True if last mutation changed PurpleOrbs
    bool      blueChanged       = false;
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
float    ComputeEnemyOrbMultiplier(int enemyLevel, bool isNgPlus, EnemyOrbCategory cat, float actualMaxHp);
int64_t  ComputeScaledRedOrbsV3(int64_t baseRedOrbs, int enemyLevel, bool isNgPlus, EnemyOrbCategory cat, float actualMaxHp);
float    GetBodyDamageForLevel(int level);
int64_t  GetBodyUpgradeCostForNextLevel(int currentLevel);
float    GetMirageDamageForLevel(int level);
int64_t  GetMirageUpgradeCostForNextLevel(int currentLevel);
int64_t  GetSkillUnlockCost(int idx);
float    GetMirageSkillDamageMul(int idx);
int32_t  GetDtExpandCostForNextRune(int currentMaxRunes, int preset);
int32_t  GetDtPresetTotalCost(int preset);
int32_t  GetBlueExpandCostForNextLevel(int32_t curLevel, int preset);
int32_t  GetBluePresetTotalCost(int preset);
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
float    GetCurrentBlueBonusMaxHp();
int32_t  GetCurrentDtMaxRunes();
bool     IsSkillUnlocked(int idx); // Mirage family only (idx 0..kMirageSkillCount-1)

// Spatial Portal ("其他" category) — one-off unlock for 400,000 Red Orbs.
// The unlock state lives in bit4 (kSkillBitPortal) of unlockedSkillsMask, so it is
// persisted through the very same "UnlockedSkillsMask" INI key (save-slot compatible:
// legacy saves simply have bit4 = 0 => portal locked).
bool     IsPortalUnlocked();                       // lock-free read of g_fastSkillMask bit4
int64_t  GetPortalUnlockCost();                    // kPortalUnlockCost (400,000)
// Primary API: the UpgradeResult is returned directly.
UpgradeResult TryUnlockPortal();                   // spends 400,000 Red Orbs, sets bit4, persists
UpgradeResult TryRefundPortal();                   // refunds 400,000 Red Orbs, clears bit4, persists
// Out-param compatibility overloads (identical semantics). The FIRST parameter has NO
// default value, so the zero-argument overloads above stay unambiguous.
bool     TryUnlockPortal(UpgradeResult* outResult, int64_t* outDeficit = nullptr);
bool     TryRefundPortal(UpgradeResult* outRes, int64_t* outRefunded = nullptr);

// Atomic purchase / mutation methods (thread-safe, immediately persist atomically on success)
bool TryUpgradeBodyDamage(UpgradeResult* outResult = nullptr, int64_t* outDeficit = nullptr);
bool TryUpgradeMirageDamage(UpgradeResult* outResult = nullptr, int64_t* outDeficit = nullptr);
bool TryUnlockMirageSkill(int idx, UpgradeResult* outResult = nullptr, int64_t* outDeficit = nullptr);
bool TryExpandDtGauge(UpgradeResult* outResult = nullptr, int32_t* outDeficit = nullptr);
UpgradeResult TryExpandBlueHp();
UpgradeResult TryRefundBlueHp(int32_t* outRefundedOrbs = nullptr);

// Per-item undo (single step / single skill) & full reset (zero-exploit exact refunds, atomic save)
bool TryRefundBodyDamage(UpgradeResult* outRes = nullptr, int64_t* outRefunded = nullptr);
bool TryRefundMirageDamage(UpgradeResult* outRes = nullptr, int64_t* outRefunded = nullptr);
bool TryRefundMirageSkill(int skillIdx, UpgradeResult* outRes = nullptr, int64_t* outRefunded = nullptr);
bool TryRefundDtGauge(UpgradeResult* outRes = nullptr, int32_t* outRefunded = nullptr);
// Full reset of every purchased upgrade (zero-exploit exact refunds, atomic save).
// Primary API (BalanceRevision=3): returns the UpgradeResult directly and refunds
// Red + Purple + Blue Orbs exactly.
UpgradeResult TryResetAllUpgrades(int64_t* outRedRefunded = nullptr, int32_t* outPurpleRefunded = nullptr, int32_t* outBlueRefunded = nullptr);
// Out-param compatibility overload (legacy callers expecting a bool + UpgradeResult out-param).
// The FIRST parameter carries NO default value, so the zero-argument overload above stays unambiguous.
bool TryResetAllUpgrades(UpgradeResult* outRes, int64_t* outRedRefunded = nullptr, int32_t* outPurpleRefunded = nullptr, int32_t* outBlueRefunded = nullptr);

// Preset switches only affect future tiers; they never shrink purchased levels or alter paid costs.
bool SetPurpleOrbPreset(int preset);
void SetBlueOrbPreset(int preset);

// Advances and persists the normal Volatile purple pity counter; true exactly every third call.
bool ConsumeVolatilePurplePity();

// Awards (or adjusts) Red, Purple and/or Blue Orbs, updates OrbHudEventState, and triggers atomic save.
void AddOrbs(int64_t red, int32_t purple, int32_t blue = 0);

} // namespace YamatoProgression
