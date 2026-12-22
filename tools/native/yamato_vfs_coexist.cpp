#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <string>
#include <utility>
#include <vector>
#include <zlib.h>

#include "chain_detour.h"
#include "config.h"
#include "yamato_vfs_coexist.h"

namespace YamatoVfsCoexist {
namespace {

using FnFsExists       = bool      (__fastcall*)(const char* relPath);
using FnFsAddSource    = bool      (__fastcall*)(const char* absPath, uint32_t flags);
using FnFsOpen         = void*     (__fastcall*)(const char* relPath, int mode, int flags);
using FnFsLength       = size_t    (__fastcall*)(void* file);
using FnFsRead         = size_t    (__fastcall*)(void* file, void* buf, size_t size);
using FnFsClose        = void      (__fastcall*)(void* file);
using FnInitGameScript = uintptr_t (__fastcall*)(const char* arg1, uint8_t arg2, uintptr_t arg3, uintptr_t arg4);

constexpr uint32_t  kFsAddSourceFlagsTop = 0x9u;
constexpr uintptr_t kRvaInitGameScript   = 0x229280ULL;
constexpr size_t    kMaxScriptBytes      = 16ULL * 1024ULL * 1024ULL;

// Verified 16-byte prologue of engine_x64_rwdi.dll!InitializeGameScript real body (+0x229280)
const uint8_t kInitGameScriptSig[16] = {
    0x48, 0x89, 0x5C, 0x24, 0x08, 0x57, 0x48, 0x81,
    0xEC, 0x50, 0x01, 0x00, 0x00, 0x0F, 0xB6, 0xFA
};

// Verbatim payload from patches/yamato_items_snippet.scr
const char kYamatoItemsSnippet[] = R"YAMATO(    Item("DMC5_Yamato", CategoryType_Melee)
    {
        Name("&DMC5_Yamato_N&");
        Description("&DMC5_Yamato_D&");
        Visibility(true);
        ItemType(ItemType_TwoHandedCloseStick);
        PhysicsScript("single_dropped_inventory.phx");
        UpgradeLevel(0);
        Condition(99999);
        CriticalCondition(11);
        Reparable(false);
        AllowedRepairs(0);
        Damage(1250.0);
        Force(38.0);
        CriticalProb(0.0);
        CriticalDamage(2.0);
        DamageRange(175.0 *0.01);
        DamageToPhysicsObjects(50.0);
        PhysicsDamageMul(1.0);
        StaminaUsage(0.0);
        ConfusionProb(0.0);
        HeadSmashProb(0.0);
        HeadCutProb(1.0);
        ArmsCutProb(1.0);
        LegsCutProb(1.0);
        WeaponBuildType(WeaponBuildType_Metal);
        DamageType(DamageType_Cut);
        CutTypesGroup(CutTypesGroup_SharpHeavy);
        Flags(1);
        InventoryMeshHq("dmc5_yamato.msh");
        InventoryMesh("dmc5_yamato.msh");
        Mesh("dmc5_yamato.msh");
        Skin("Default");
        SkinTag("Weapon_Craft0");
        AnimPrefix("DMCYamato");
        HudIcon("weapon_katana");
        MinHitSeverity(HitSeverity_Light);
        MaxHitSeverity(HitSeverity_Medium);
        HorizontalAttackDamageMul(1.0);
        TwoHanded(false);
        HolderElement("r_thigh");
        HolderOffset([0.0,10.0,10.0] *[0.01, 0.01, 0.01]);
        HolderAngle([0.0,0.0,-90.0]);
        DestroySound("damaged_sharp_weapon_XX.wav");
        AiHitSound("dmcyamato");
        use HitEffects_Sharp();
        use PickupSounds_Default();
        DamageSize(4.5);
        StatsType(StatsType_Cut);
        FF_EffectName("Hit_Sharp");
        FF_Left(0.55);
        FF_Right(0.55);
        FF_Duration(0.18);
        FF_FadeOut(0.0);
        SoundDamagedHit("damaged_sharp_weapon_XX.wav");
        ThrowBeginSound("dmcyamato_throw.wav");
        Color(Color_Platinum);
        GenLevelMin(1);
        GenLevelMax(1);
        AchType(AchType_Machete);
        DismantleResultItem("Craft_MetalScrap");
        DismantleResultItemCnt(1);
        CraftingSlots(0,0);
        UniqueFxNameBase("short_sword_c");
        RestrictionFlags(0);
        RagdollBehaviorPrefix("StickSharp");
        HandInertiaFactor(1.8);
        Price(0);
        GenType(GenType_MeleeWeapon);
    }

    // Legacy save-compatibility stubs (hidden; never granted on new saves, prevents crash on pre-cleanup saves)
    Item("Craftplan_DMC5_Yamato", CategoryType_Collectable)
    {
        Name("&Craftplan_DMC5_Yamato_N&");
        Description("&Craftplan_DMC5_Yamato_D&");
        Visibility(false);
        ItemType(ItemType_CraftPlan);
        Price(0);
        Mesh("blueprint.msh");
        Skin("default");
        RequiredItem("Craft_MetalScrap", 30);
        CraftedItem("DMC5_Yamato", 1, 1);
        CraftplanType("Utility");
        Color(Color_White);
        UniqueSaveID(12011);
        HudIcon("blueprint_a");
        GameVersion(33);
    }

    Item("Craftplan_DMC5_Yamato_Resonance", CategoryType_Collectable)
    {
        Name("&Craftplan_DMC5_Yamato_Resonance_N&");
        Description("&Craftplan_DMC5_Yamato_Resonance_D&");
        Visibility(false);
        ItemType(ItemType_CraftPlan);
        Price(0);
        Mesh("blueprint.msh");
        Skin("default");
        RequiredItem("Craft_MetalScrap", 5);
        CraftedItem("DMC5_Yamato", 1, 1);
        CraftplanType("Utility");
        Color(Color_White);
        UniqueSaveID(12012);
        HudIcon("blueprint_a");
        GameVersion(33);
    })YAMATO";

// Verbatim payload from patches/new_files/data/scripts/audio/dmc5_snd_groups.scr
const char kDmc5SndGroupsScr[] = R"YAMATO(// DMC5 Yamato custom SoundGroups (included via snd_groups.scr)

SoundGroup("player_weapon_dmcyamato_empty")
{
    Sound("empty_dmcyamato_right_00")
    Sound("empty_dmcyamato_right_01")
    Sound("empty_dmcyamato_right_02")
    Sound("empty_dmcyamato_right_03")
    Sound("empty_dmcyamato_left_00")
    Sound("empty_dmcyamato_left_01")
    Sound("empty_dmcyamato_left_02")
    Sound("empty_dmcyamato_left_03")
    Sound("empty_dmcyamato_00")
    Sound("empty_dmcyamato_01")
    Sound("empty_dmcyamato_02")
    Sound("empty_dmcyamato_03")

    GroupProperties()
    {
        Volume(0.92)
        PitchRange(0.97, 1.03)
        Bus(7)
        MinDistance(2.00)
        RollOff(0.70)
    }
}

SoundGroup("player_weapon_dmcyamato_charge")
{
    Sound("charge_dmcyamato_00")
    Sound("charge_dmcyamato_01")

    GroupProperties()
    {
        Volume(1.35)
        PitchRange(0.98, 1.02)
        Bus(7)
        MaxInstances(1)
        MinDistance(1.50)
    }
}

SoundGroup("player_weapon_dmcyamato_hit")
{
    Sound("hit_dmcyamato_00")
    Sound("hit_dmcyamato_01")
    Sound("hit_dmcyamato_02")
    Sound("hit_dmcyamato_03")
    Sound("hit_dmcyamato_04")
    Sound("hit_dmcyamato_05")
    Sound("hit_dmcyamato_finisher_back")

    GroupProperties()
    {
        Volume(1.25)
        PitchRange(0.92, 1.02)
        Bus(7)
        MinDistance(1.50)
    }
}

SoundGroup("player_weapon_dmcyamato_hit_head")
{
    Sound("hit_head_dmcyamato_00")
    Sound("hit_head_dmcyamato_01")
    Sound("hit_head_dmcyamato_02")

    GroupProperties()
    {
        Volume(1.60)
        PitchRange(0.92, 1.02)
        HDRWndMapping(1.00, 0.90)
        Bus(7)
        MinDistance(1.50)
    }
}

SoundGroup("player_weapon_dmcyamato_throw")
{
    Sound("dmcyamato_throw")

    GroupProperties()
    {
        Volume(0.90)
        Bus(7)
    }
}
)YAMATO";

struct FsApi {
    FnFsExists    exists    = nullptr;
    FnFsAddSource addSource = nullptr;
    FnFsOpen      open      = nullptr;
    FnFsLength    length    = nullptr;
    FnFsRead      read      = nullptr;
    FnFsClose     close     = nullptr;

    bool ReadyForRead() const {
        return exists && open && length && read && close;
    }
    bool ReadyForOverlay() const {
        return ReadyForRead() && addSource;
    }
};

ChainDetour64     g_initScriptDetour;
std::string       g_storedGameDir;
std::atomic<bool> g_hookInstalled{false};
std::atomic<bool> g_hookFired{false};
std::atomic<bool> g_overlayMounted{false};
std::atomic<bool> g_coexistAttempted{false};

bool BindFsApi(FsApi& api) {
    HMODULE hFs = GetModuleHandleA("filesystem_x64_rwdi.dll");
    if (!hFs) return false;
    api.exists    = reinterpret_cast<FnFsExists>(reinterpret_cast<void*>(GetProcAddress(hFs, "?exists@fs@@YA_NPEBD@Z")));
    api.addSource = reinterpret_cast<FnFsAddSource>(reinterpret_cast<void*>(GetProcAddress(hFs, "?add_source@fs@@YA_NPEBDW4ENUM@FFSAddSourceFlags@@@Z")));
    api.open      = reinterpret_cast<FnFsOpen>(reinterpret_cast<void*>(GetProcAddress(hFs, "?open@fs@@YAPEAUSFsFile@@PEBDW4TYPE@EFSMode@@W4FLAGS@FFSOpenFlags@@@Z")));
    api.length    = reinterpret_cast<FnFsLength>(reinterpret_cast<void*>(GetProcAddress(hFs, "?length@fs@@YA_KPEAUSFsFile@@@Z")));
    api.read      = reinterpret_cast<FnFsRead>(reinterpret_cast<void*>(GetProcAddress(hFs, "?read@fs@@YA_KPEAUSFsFile@@PEAX_K@Z")));
    api.close     = reinterpret_cast<FnFsClose>(reinterpret_cast<void*>(GetProcAddress(hFs, "?close@fs@@YAXPEAUSFsFile@@@Z")));
    return api.ReadyForRead();
}

bool ReadVfsFile(const FsApi& api, const char* relPath, std::string& out) {
    out.clear();
    if (!api.ReadyForRead() || !relPath) return false;
    void* f = api.open(relPath, 0, 0);
    if (!f) return false;

    size_t len = api.length(f);
    if (len == 0 || len == static_cast<size_t>(-1) || len > kMaxScriptBytes) {
        api.close(f);
        return false;
    }

    out.resize(len);
    size_t total = 0;
    while (total < len) {
        size_t got = api.read(f, &out[total], len - total);
        if (got == 0 || got == static_cast<size_t>(-1)) {
            break;
        }
        total += got;
    }
    api.close(f);
    out.resize(total);
    return total > 0;
}

std::string DetectEol(const std::string& text) {
    return (text.find("\r\n") != std::string::npos) ? "\r\n" : "\n";
}

std::string NormalizeEolAndTrimRight(const char* src, const std::string& eol) {
    std::string out;
    out.reserve(std::strlen(src) + 128);
    for (const char* p = src; *p; ++p) {
        if (*p == '\r') {
            if (p[1] == '\n') ++p;
            out += eol;
        } else if (*p == '\n') {
            out += eol;
        } else {
            out.push_back(*p);
        }
    }
    while (!out.empty() && (out.back() == '\r' || out.back() == '\n')) {
        out.pop_back();
    }
    return out;
}

void TrimTrailingEol(std::string& text) {
    while (!text.empty() && (text.back() == '\r' || text.back() == '\n')) {
        text.pop_back();
    }
}

bool InjectInventorySpecial(std::string& text) {
    if (text.find("Item(\"DMC5_Yamato\"") != std::string::npos) return true;
    const std::string eol = DetectEol(text);
    const std::string anchor = "DamageAndForceSpreadCurve(Color_White, \"wpn_melee_damage_spread_white\");";
    size_t idx = text.find(anchor);
    if (idx == std::string::npos) return false;
    size_t lineStart = text.rfind('\n', idx);
    size_t insertPos = (lineStart == std::string::npos) ? 0 : (lineStart + 1);
    std::string snippet = NormalizeEolAndTrimRight(kYamatoItemsSnippet, eol);
    text.insert(insertPos, snippet + eol + eol);
    return true;
}

bool InjectValidItemIds(std::string& text) {
    if (text.find("\"DMC5_Yamato\"") != std::string::npos) return true;
    if (text.find("Item(3210,") != std::string::npos) return false;
    size_t lastBrace = text.rfind('}');
    if (lastBrace == std::string::npos) return false;
    const std::string eol = DetectEol(text);
    std::string ins;
    ins += "\tItem(3210, \"DMC5_Yamato\");" + eol;
    ins += "\tItem(3215, \"Craftplan_DMC5_Yamato\");" + eol;
    ins += "\tItem(3216, \"Craftplan_DMC5_Yamato_Resonance\");" + eol;
    text.insert(lastBrace, ins);
    return true;
}

bool InjectPlayerBlendParams(std::string& text) {
    if (text.find("\"DMCYamato\"") != std::string::npos) return true;
    const std::string needle = "\"Stick2Close\"";
    const std::string repl   = "\"Stick2Close\", \"DMCYamato\"";
    size_t count = 0;
    size_t pos   = 0;
    while ((pos = text.find(needle, pos)) != std::string::npos) {
        text.replace(pos, needle.size(), repl);
        pos += repl.size();
        ++count;
    }
    return count > 0;
}

bool InjectAudioData(std::string& text) {
    if (text.find("LoadAudioBanks(\"dmc5_yamato\")") != std::string::npos) return true;
    const std::string eol    = DetectEol(text);
    const std::string marker = "LoadAudioBanks(\"all_in_maps_persistant\")";
    std::string out;
    out.reserve(text.size() + 256);

    size_t inserted = 0;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t nl = text.find('\n', pos);
        size_t lineEnd = (nl == std::string::npos) ? text.size() : (nl + 1);
        std::string line = text.substr(pos, lineEnd - pos);
        out += line;
        if (line.find(marker) != std::string::npos) {
            size_t indLen = 0;
            while (indLen < line.size() && (line[indLen] == ' ' || line[indLen] == '\t')) {
                ++indLen;
            }
            std::string indent = (indLen > 0) ? line.substr(0, indLen) : "    ";
            out += indent + "LoadAudioBanks(\"dmc5_yamato\")" + eol;
            ++inserted;
        }
        pos = lineEnd;
    }
    if (inserted == 0) return false;
    text.swap(out);
    return true;
}

bool InjectSndGroups(std::string& text) {
    if (text.find("dmc5_snd_groups.scr") != std::string::npos) return true;
    const std::string eol = DetectEol(text);
    TrimTrailingEol(text);
    text += eol + "!include(\"dmc5_snd_groups.scr\")" + eol;
    return true;
}

bool EnsureDirRecursiveA(const std::string& dir) {
    if (dir.empty()) return false;
    std::string cur;
    cur.reserve(dir.size());
    for (size_t i = 0; i < dir.size(); ++i) {
        char c = dir[i];
        if (c == '/') c = '\\';
        cur.push_back(c);
        if (c == '\\' && i > 2) {
            CreateDirectoryA(cur.c_str(), nullptr);
        }
    }
    if (CreateDirectoryA(cur.c_str(), nullptr)) return true;
    DWORD attr = GetFileAttributesA(cur.c_str());
    return (attr != INVALID_FILE_ATTRIBUTES) && ((attr & FILE_ATTRIBUTE_DIRECTORY) != 0);
}

bool WriteFileAtomicA(const std::string& path, const std::string& data) {
    size_t slash = path.find_last_of("\\/");
    if (slash != std::string::npos) {
        if (!EnsureDirRecursiveA(path.substr(0, slash))) {
            return false;
        }
    }
    std::string tmpPath = path + ".tmp";
    HANDLE hFile = CreateFileA(tmpPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        return false;
    }
    DWORD written = 0;
    bool ok = true;
    if (!data.empty()) {
        const BYTE* p = reinterpret_cast<const BYTE*>(data.data());
        size_t rem = data.size();
        while (rem > 0) {
            DWORD chunk = (rem > 0x40000000ULL) ? 0x40000000u : static_cast<DWORD>(rem);
            if (!WriteFile(hFile, p, chunk, &written, nullptr) || written != chunk) {
                ok = false;
                break;
            }
            p += chunk;
            rem -= chunk;
        }
    }
    CloseHandle(hFile);
    if (!ok) {
        DeleteFileA(tmpPath.c_str());
        return false;
    }
    if (!MoveFileExA(tmpPath.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileA(tmpPath.c_str());
        return false;
    }
    return true;
}

bool WriteDeflateZipAtomicA(const std::string& outPath,
                            const std::vector<std::pair<std::string, std::string>>& entries) {
    auto appendU16 = [](std::string& dst, uint16_t v) {
        dst.push_back(static_cast<char>(v & 0xFFu));
        dst.push_back(static_cast<char>((v >> 8) & 0xFFu));
    };
    auto appendU32 = [](std::string& dst, uint32_t v) {
        dst.push_back(static_cast<char>(v & 0xFFu));
        dst.push_back(static_cast<char>((v >> 8) & 0xFFu));
        dst.push_back(static_cast<char>((v >> 16) & 0xFFu));
        dst.push_back(static_cast<char>((v >> 24) & 0xFFu));
    };

    struct CentralRec {
        std::string name;
        uint32_t    localOffset;
        uint32_t    crc;
        uint32_t    compSize;
        uint32_t    rawSize;
    };

    std::string zipBuf;
    zipBuf.reserve(256 * 1024);
    std::vector<CentralRec> recs;
    recs.reserve(entries.size());

    constexpr uint16_t kDosTime = 0x0000u;
    constexpr uint16_t kDosDate = 0x5421u; // 2022-01-01

    for (const auto& kv : entries) {
        const std::string& name = kv.first;
        const std::string& raw  = kv.second;

        uLong crc = crc32(0L, Z_NULL, 0);
        if (!raw.empty()) {
            crc = crc32(crc, reinterpret_cast<const Bytef*>(raw.data()), static_cast<uInt>(raw.size()));
        }

        z_stream zs = {};
        if (deflateInit2(&zs, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK) {
            return false;
        }
        const uLong bound = deflateBound(&zs, static_cast<uLong>(raw.size())) + 64u;
        std::string comp(bound, '\0');
        zs.next_in   = raw.empty() ? Z_NULL : reinterpret_cast<Bytef*>(const_cast<char*>(raw.data()));
        zs.avail_in  = static_cast<uInt>(raw.size());
        zs.next_out  = reinterpret_cast<Bytef*>(&comp[0]);
        zs.avail_out = static_cast<uInt>(comp.size());

        const int rc = deflate(&zs, Z_FINISH);
        const uint32_t compSize = static_cast<uint32_t>(zs.total_out);
        deflateEnd(&zs);
        if (rc != Z_STREAM_END) {
            return false;
        }
        comp.resize(compSize);

        const uint32_t rawSize     = static_cast<uint32_t>(raw.size());
        const uint32_t localOffset = static_cast<uint32_t>(zipBuf.size());
        const uint16_t nameLen     = static_cast<uint16_t>(name.size());

        // Local File Header (30 bytes)
        appendU32(zipBuf, 0x04034B50u);
        appendU16(zipBuf, 20u);       // version needed
        appendU16(zipBuf, 0x0000u);   // general purpose flags
        appendU16(zipBuf, 8u);        // DEFLATE
        appendU16(zipBuf, kDosTime);
        appendU16(zipBuf, kDosDate);
        appendU32(zipBuf, static_cast<uint32_t>(crc));
        appendU32(zipBuf, compSize);
        appendU32(zipBuf, rawSize);
        appendU16(zipBuf, nameLen);
        appendU16(zipBuf, 0u);        // extra length
        zipBuf.append(name);
        zipBuf.append(comp);

        recs.push_back(CentralRec{name, localOffset, static_cast<uint32_t>(crc), compSize, rawSize});
    }

    const uint32_t cdOffset = static_cast<uint32_t>(zipBuf.size());
    for (const auto& r : recs) {
        // Central Directory Header (46 bytes)
        appendU32(zipBuf, 0x02014B50u);
        appendU16(zipBuf, 20u);       // version made by
        appendU16(zipBuf, 20u);       // version needed
        appendU16(zipBuf, 0x0000u);   // flags
        appendU16(zipBuf, 8u);        // DEFLATE
        appendU16(zipBuf, kDosTime);
        appendU16(zipBuf, kDosDate);
        appendU32(zipBuf, r.crc);
        appendU32(zipBuf, r.compSize);
        appendU32(zipBuf, r.rawSize);
        appendU16(zipBuf, static_cast<uint16_t>(r.name.size()));
        appendU16(zipBuf, 0u);        // extra length
        appendU16(zipBuf, 0u);        // comment length
        appendU16(zipBuf, 0u);        // disk start
        appendU16(zipBuf, 0u);        // internal attr
        appendU32(zipBuf, 0u);        // external attr
        appendU32(zipBuf, r.localOffset);
        zipBuf.append(r.name);
    }
    const uint32_t cdSize = static_cast<uint32_t>(zipBuf.size()) - cdOffset;

    // End of Central Directory (22 bytes)
    const uint16_t entryCount = static_cast<uint16_t>(recs.size());
    appendU32(zipBuf, 0x06054B50u);
    appendU16(zipBuf, 0u);            // disk number
    appendU16(zipBuf, 0u);            // cd start disk
    appendU16(zipBuf, entryCount);    // entries on disk
    appendU16(zipBuf, entryCount);    // total entries
    appendU32(zipBuf, cdSize);
    appendU32(zipBuf, cdOffset);
    appendU16(zipBuf, 0u);            // comment length

    return WriteFileAtomicA(outPath, zipBuf);
}

bool IsAddrReadable(const void* addr, size_t len) {
    if (!addr || len == 0) return false;
    MEMORY_BASIC_INFORMATION mbi = {};
    if (VirtualQuery(addr, &mbi, sizeof(mbi)) == 0) return false;
    if (mbi.State != MEM_COMMIT) return false;
    constexpr DWORD kBadProt = PAGE_NOACCESS | PAGE_GUARD;
    if (mbi.Protect & kBadProt) return false;
    uintptr_t start = reinterpret_cast<uintptr_t>(addr);
    uintptr_t base  = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
    return (start >= base) && ((start - base + len) <= mbi.RegionSize);
}

void EnsureRuntimeCoexistOnVfs() {
    if (g_coexistAttempted.exchange(true)) return;
    g_hookFired.store(true, std::memory_order_release);

    FsApi api;
    if (!BindFsApi(api) || !api.ReadyForOverlay()) {
        LogMsg("[VfsCoexist] Skipped: filesystem_x64_rwdi.dll APIs unavailable");
        return;
    }

    const char* kRelInv    = "data/scripts/inventory/inventory_special.scr";
    const char* kRelIds    = "data/scripts/inventory/validitemids.scr";
    const char* kRelBlend  = "data/characters/animations/animscripts/playerblendparams.scr";
    const char* kRelAudio  = "data/scripts/audio/audiodata.scr";
    const char* kRelSndGrp = "data/scripts/audio/snd_groups.scr";
    const char* kRelDmcSnd = "data/scripts/audio/dmc5_snd_groups.scr";

    std::string inv, ids, blend, audio, sndGrp;
    const bool gotInv    = ReadVfsFile(api, kRelInv, inv);
    const bool gotIds    = ReadVfsFile(api, kRelIds, ids);
    const bool gotBlend  = ReadVfsFile(api, kRelBlend, blend);
    const bool gotAudio  = ReadVfsFile(api, kRelAudio, audio);
    const bool gotSndGrp = ReadVfsFile(api, kRelSndGrp, sndGrp);
    const bool hasDmcSnd = api.exists(kRelDmcSnd);

    const bool missInv     = !gotInv    || (inv.find("Item(\"DMC5_Yamato\"") == std::string::npos);
    const bool missIds     = !gotIds    || (ids.find("\"DMC5_Yamato\"") == std::string::npos);
    const bool missBlend   = !gotBlend  || (blend.find("\"DMCYamato\"") == std::string::npos);
    const bool missAudio   = !gotAudio  || (audio.find("LoadAudioBanks(\"dmc5_yamato\")") == std::string::npos);
    const bool missSndGrp  = !gotSndGrp || (sndGrp.find("dmc5_snd_groups.scr") == std::string::npos);
    const bool missSndFile = !hasDmcSnd;

    if (!missInv && !missIds && !missBlend && !missAudio && !missSndGrp && !missSndFile) {
        LogMsg("[VfsCoexist] Live VFS already complete (all 6 Yamato markers present; no overlay needed)");
        return;
    }

    if (!gotInv || !gotIds || !gotBlend || !gotAudio || !gotSndGrp) {
        LogMsg("[VfsCoexist] Read failed: inv=%d ids=%d blend=%d audio=%d sndGrp=%d (aborting overlay)",
               gotInv ? 1 : 0, gotIds ? 1 : 0, gotBlend ? 1 : 0, gotAudio ? 1 : 0, gotSndGrp ? 1 : 0);
        return;
    }

    const bool hadHfBefore   = (inv.find("Item(\"MGR_HF_Blade\"") != std::string::npos);
    const bool hadMuraBefore = (inv.find("Item(\"MGR_HF_Murasama\"") != std::string::npos);

    const bool okInv    = InjectInventorySpecial(inv);
    const bool okIds    = InjectValidItemIds(ids);
    const bool okBlend  = InjectPlayerBlendParams(blend);
    const bool okAudio  = InjectAudioData(audio);
    const bool okSndGrp = InjectSndGroups(sndGrp);

    if (!okInv || !okIds || !okBlend || !okAudio || !okSndGrp) {
        LogMsg("[VfsCoexist] Inject failed: inv=%d ids=%d blend=%d audio=%d sndGrp=%d (aborting overlay)",
               okInv ? 1 : 0, okIds ? 1 : 0, okBlend ? 1 : 0, okAudio ? 1 : 0, okSndGrp ? 1 : 0);
        return;
    }

    const bool memYamatoOk =
        (inv.find("Item(\"DMC5_Yamato\"") != std::string::npos) &&
        (ids.find("\"DMC5_Yamato\"") != std::string::npos);
    const bool memHfOk =
        (!hadHfBefore || (inv.find("Item(\"MGR_HF_Blade\"") != std::string::npos &&
                          ids.find("\"MGR_HF_Blade\"") != std::string::npos)) &&
        (!hadMuraBefore || (inv.find("Item(\"MGR_HF_Murasama\"") != std::string::npos &&
                            ids.find("\"MGR_HF_Murasama\"") != std::string::npos));
    if (!memYamatoOk || !memHfOk) {
        LogMsg("[VfsCoexist] In-memory sanity check failed: yamato=%d hfPreserved=%d (aborting overlay)",
               memYamatoOk ? 1 : 0, memHfOk ? 1 : 0);
        return;
    }

    if (g_storedGameDir.empty()) {
        LogMsg("[VfsCoexist] Stored game directory empty (aborting overlay)");
        return;
    }

    // Pure script .mpak archive (ZippedDataArchive priority, invisible to DLMM *.pak scan,
    // NO common_texts_all.bin — Plan A+ compliant!)
    const std::string mpakPath = g_storedGameDir + "\\mods\\DMC5_Yamato\\runtime_coexist.mpak";
    const std::string dmcSndPayload(kDmc5SndGroupsScr);

    const std::vector<std::pair<std::string, std::string>> mpakEntries = {
        { "data/characters/animations/animscripts/playerblendparams.scr", blend },
        { "data/scripts/audio/audiodata.scr",                             audio },
        { "data/scripts/audio/dmc5_snd_groups.scr",                       dmcSndPayload },
        { "data/scripts/audio/snd_groups.scr",                            sndGrp },
        { "data/scripts/inventory/inventory_special.scr",                 inv },
        { "data/scripts/inventory/validitemids.scr",                      ids },
    };

    if (!WriteDeflateZipAtomicA(mpakPath, mpakEntries)) {
        LogMsg("[VfsCoexist] Failed writing runtime coexist archive '%s'", mpakPath.c_str());
        return;
    }

    const bool addOk = api.addSource(mpakPath.c_str(), kFsAddSourceFlagsTop);

    std::string postInv, postIds;
    const bool postGotInv = ReadVfsFile(api, kRelInv, postInv);
    const bool postGotIds = ReadVfsFile(api, kRelIds, postIds);
    const bool postYamatoOk =
        postGotInv && postGotIds &&
        (postInv.find("Item(\"DMC5_Yamato\"") != std::string::npos) &&
        (postIds.find("\"DMC5_Yamato\"") != std::string::npos) &&
        api.exists(kRelDmcSnd);
    const bool postHfOk =
        (!hadHfBefore || (postGotInv && postInv.find("Item(\"MGR_HF_Blade\"") != std::string::npos &&
                          postGotIds && postIds.find("\"MGR_HF_Blade\"") != std::string::npos)) &&
        (!hadMuraBefore || (postGotInv && postInv.find("Item(\"MGR_HF_Murasama\"") != std::string::npos &&
                            postGotIds && postIds.find("\"MGR_HF_Murasama\"") != std::string::npos));

    g_overlayMounted.store(addOk && postYamatoOk, std::memory_order_release);

    LogMsg("[VfsCoexist] Shadowed(inv=%d ids=%d blend=%d audio=%d sndGrp=%d dmcSnd=%d) -> overlay='%s' addOk=%d postYamato=%d postHf=%d (hadHf=%d hadMura=%d)",
           missInv ? 1 : 0, missIds ? 1 : 0, missBlend ? 1 : 0, missAudio ? 1 : 0, missSndGrp ? 1 : 0, missSndFile ? 1 : 0,
           mpakPath.c_str(), addOk ? 1 : 0, postYamatoOk ? 1 : 0, postHfOk ? 1 : 0,
           hadHfBefore ? 1 : 0, hadMuraBefore ? 1 : 0);
}

uintptr_t __fastcall Hook_InitializeGameScriptBody(const char* arg1, uint8_t arg2, uintptr_t arg3, uintptr_t arg4) {
    EnsureRuntimeCoexistOnVfs();
    auto orig = g_initScriptDetour.Original<FnInitGameScript>();
    return orig ? orig(arg1, arg2, arg3, arg4) : 0;
}

} // namespace

void InstallEarlyHook(const char* gameDir) {
    g_storedGameDir = gameDir ? gameDir : "";
    while (!g_storedGameDir.empty() && (g_storedGameDir.back() == '\\' || g_storedGameDir.back() == '/')) {
        g_storedGameDir.pop_back();
    }

    HMODULE hEngine = nullptr;
    for (int i = 0; i < 200; ++i) {
        hEngine = GetModuleHandleA("engine_x64_rwdi.dll");
        if (hEngine) break;
        Sleep(1);
    }

    const bool gamedllAlreadyLoaded = (GetModuleHandleA("gamedll_x64_rwdi.dll") != nullptr);
    if (!hEngine) {
        LogMsg("[VfsCoexist] Early hook skipped: engine_x64_rwdi.dll not loaded within 200ms (gamedllAlreadyLoaded=%d)",
               gamedllAlreadyLoaded ? 1 : 0);
        return;
    }

    uint8_t* target = nullptr;
    auto* pExport = reinterpret_cast<uint8_t*>(
        reinterpret_cast<void*>(GetProcAddress(hEngine, "InitializeGameScript")));
    if (pExport && IsAddrReadable(pExport, 5) && pExport[0] == 0xE9) {
        int32_t rel32 = 0;
        std::memcpy(&rel32, pExport + 1, sizeof(rel32));
        uint8_t* cand = pExport + 5 + rel32;
        if (IsAddrReadable(cand, sizeof(kInitGameScriptSig)) &&
            std::memcmp(cand, kInitGameScriptSig, sizeof(kInitGameScriptSig)) == 0) {
            target = cand;
        }
    }

    if (!target) {
        uint8_t* fallback = reinterpret_cast<uint8_t*>(hEngine) + kRvaInitGameScript;
        if (IsAddrReadable(fallback, sizeof(kInitGameScriptSig)) &&
            std::memcmp(fallback, kInitGameScriptSig, sizeof(kInitGameScriptSig)) == 0) {
            target = fallback;
        }
    }

    bool ok = false;
    if (target) {
        ok = g_initScriptDetour.Install(
            target,
            reinterpret_cast<void*>(&Hook_InitializeGameScriptBody),
            sizeof(kInitGameScriptSig),
            kInitGameScriptSig,
            sizeof(kInitGameScriptSig),
            true);
    }

    g_hookInstalled.store(ok, std::memory_order_release);
    LogMsg("[VfsCoexist] Early hook on InitializeGameScript body -> ok=%d target=%p gamedllAlreadyLoaded=%d",
           ok ? 1 : 0, reinterpret_cast<void*>(target), gamedllAlreadyLoaded ? 1 : 0);
}

void UninstallEarlyHook() {
    if (g_initScriptDetour.IsInstalled()) {
        g_initScriptDetour.Uninstall();
    }
    g_hookInstalled.store(false, std::memory_order_release);
}

LiveScriptProbe ProbeLiveVfs(bool checkMgrr) {
    LiveScriptProbe p;
    p.hookInstalled  = g_hookInstalled.load(std::memory_order_acquire);
    p.hookFired      = g_hookFired.load(std::memory_order_acquire);
    p.overlayMounted = g_overlayMounted.load(std::memory_order_acquire);

    FsApi api;
    if (!BindFsApi(api)) {
        return p;
    }

    p.checked = true;
    p.yamatoSndGrp = api.exists("data/scripts/audio/dmc5_snd_groups.scr");
    std::string inv, ids;
    const bool gotInv = ReadVfsFile(api, "data/scripts/inventory/inventory_special.scr", inv);
    const bool gotIds = ReadVfsFile(api, "data/scripts/inventory/validitemids.scr", ids);
    p.yamatoInvDef  = gotInv && (inv.find("Item(\"DMC5_Yamato\"") != std::string::npos);
    p.yamatoValidId = gotIds && (ids.find("\"DMC5_Yamato\"") != std::string::npos);

    if (checkMgrr) {
        p.mgrrSndGrp  = api.exists("data/scripts/audio/mgrr_snd_groups.scr");
        p.mgrrInvDef  = gotInv && (inv.find("Item(\"MGR_HF_Blade\"") != std::string::npos);
        p.mgrrValidId = gotIds && (ids.find("\"MGR_HF_Blade\"") != std::string::npos);
    }
    return p;
}

} // namespace YamatoVfsCoexist
