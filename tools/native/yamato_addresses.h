#pragma once
#include <cstdint>

namespace YamatoProfile {
enum class Build { Unknown, Steam155, Epic155 };
// Written once by the initialization thread before installing gameplay and UI hooks.
inline Build active = Build::Unknown;

struct Address {
    uintptr_t steam, epic;
    constexpr uintptr_t forBuild(Build b) const {
        return b == Build::Steam155 ? steam : b == Build::Epic155 ? epic : 0;
    }
    uintptr_t get() const { return forBuild(active); }
};

// Paired RVAs for the two exact DLL sets in yamato_profile.h.
// Code was matched by instruction sequence, data by RIP-relative references.
inline constexpr Address RVA_ENGINE_ANIM_UPDATE            {0x000DF280, 0x000DEE60};
inline constexpr Address RVA_ENGINE_TAKE_DAMAGE            {0x0013E310, 0x0013DF80};
inline constexpr Address RVA_ENGINE_RAGDOLL_LOOP           {0x003C2450, 0x003C18B0};
inline constexpr Address RVA_ENGINE_RAGDOLL_LOOP_CONT      {0x003C245E, 0x003C18BE};
inline constexpr Address RVA_ENGINE_RAGDOLL_LOOP_EXIT      {0x003C25A6, 0x003C1A06};
inline constexpr Address RVA_GAME_GLOBAL_GAMEDI            {0x01C16348, 0x01C15298};
inline constexpr Address RVA_GAME_GLOBAL_SAVEGAME          {0x01C16378, 0x01C152C8};
inline constexpr Address RVA_GAME_LOAD_SAVED_STATE         {0x004BF430, 0x004BF3A0};
inline constexpr Address RVA_GAME_GLOBAL_MENULEVEL         {0x01C16470, 0x01C153C0};
inline constexpr Address RVA_GAME_GLOBAL_LOCAL_PROG        {0x01C122C8, 0x01C11218};
inline constexpr Address RVA_GAME_SCREENID_INGAME          {0x01BA7740, 0x01BA6740};
inline constexpr Address RVA_GAME_SCREENID_MAIN            {0x01BA76A4, 0x01BA66A4};
inline constexpr Address RVA_GAME_IS_IN_CUTSCENE           {0x0045CEB0, 0x0045CE20};
inline constexpr Address RVA_GAME_GLOBAL_ENGRES            {0x01C11A70, 0x01C109C0};
inline constexpr Address RVA_GAME_IAT_FREE                 {0x0137A3D0, 0x013793D0};
inline constexpr Address RVA_GAME_IAT_SET_VISIBLE          {0x0137C500, 0x0137B500};
inline constexpr Address RVA_GAME_SPATIAL_SPHERE           {0x00121E90, 0x00121E90};
inline constexpr Address RVA_GAME_APPLY_SHOCKWAVE          {0x00DC7190, 0x00DC6630};
inline constexpr Address RVA_GAME_START_STEP_MOVE          {0x00D45B90, 0x00D45030};
inline constexpr Address RVA_GAME_WMC_ON_ACTION            {0x00DB3720, 0x00DB2BC0};
inline constexpr Address RVA_GAME_WMC_SET_CUR_ATK          {0x00DBD5C0, 0x00DBCA60};
inline constexpr Address RVA_GAME_WMC_CHECK_WPN_CHANGED    {0x00DC1450, 0x00DC08F0};
inline constexpr Address RVA_GAME_WMC_ATTACK_DUR           {0x00DB89F0, 0x00DB7E90};
inline constexpr Address RVA_GAME_WMC_SETUP_HITWIN         {0x00DC9320, 0x00DC87C0};
inline constexpr Address RVA_GAME_WMC_UPD_THROW_AIM        {0x00DC04C0, 0x00DBF960};
inline constexpr Address RVA_GAME_WMC_EXEC_THROW           {0x00DC6F30, 0x00DC63D0};
inline constexpr Address RVA_GAME_WTC_ON_ACTION            {0x00DD1120, 0x00DD05C0};
inline constexpr Address RVA_GAME_GET_MELEE_DMG            {0x00BB8330, 0x00BB77D0};
inline constexpr Address RVA_GAME_DECREASE_COND            {0x006EAEF0, 0x006EAE60};
inline constexpr Address RVA_GAME_DURABILITY_LOSS          {0x00BB93A0, 0x00BB8840};
inline constexpr Address RVA_GAME_CRAFTING_SLOTS0          {0x007472C0, 0x00747230};
inline constexpr Address RVA_GAME_ITEM_GET_DAMAGE          {0x00743EE0, 0x00743E50};
inline constexpr Address RVA_GAME_CTX_VTABLE               {0x01563750, 0x01562578};
inline constexpr Address RVA_GAME_CTX_GET_NAME             {0x0074AA60, 0x0074A9D0};
inline constexpr Address RVA_GAME_GET_SKILL_MODS           {0x004298A0, 0x004298A0};
inline constexpr Address RVA_GAME_GET_EQUIPPED_ITEM        {0x00BA7BF0, 0x00BA7090};
inline constexpr Address RVA_GAME_CRAFT_ITEM               {0x0037BDC0, 0x0037BDC0};
inline constexpr Address RVA_GAME_HUD_ENEMY_HP             {0x005D0740, 0x005D06B0};
inline constexpr Address RVA_GAME_FPP_CAM_UPDATE           {0x003431D0, 0x003431D0};
inline constexpr Address RVA_GAME_CALC_FALL_DMG            {0x00BD7C00, 0x00BD70A0};
inline constexpr Address RVA_GAME_PLAYER_MAX_HEALTH        {0x00BA7170, 0x00BA6610};
inline constexpr Address RVA_GAME_NGPLUS_FLAG              {0x01C11F8F, 0x01C10EDF};
inline constexpr Address RVA_GAME_ARMOR_DAMAGE             {0x00279AF0, 0x00279AF0};
inline constexpr Address RVA_GAME_SLOT_BOUNDS_LOOP1        {0x00BB5811, 0x00BB4CB1};
inline constexpr Address RVA_GAME_SLOT_BOUNDS_LOOP2        {0x00BB5961, 0x00BB4E01};
inline constexpr Address RVA_GAME_ARMOR_BONE_TABLE         {0x0139DBB0, 0x0139CBB0};
inline constexpr Address RVA_VTBL_ARMORED_LOGIC_MOD        {0x01443F78, 0x01442EC0};
inline constexpr Address RVA_VTBL_BTZ_SUICIDER_LOGIC_MOD   {0x01448430, 0x01447378};
inline constexpr Address RVA_VTBL_HUMAN_LOGIC_MOD          {0x01457C38, 0x01456B68};
inline constexpr Address RVA_VTBL_INFECTED_LOGIC_MOD       {0x01459878, 0x014587A8};
inline constexpr Address RVA_VTBL_PRIME_LOGIC_MOD          {0x0145ED18, 0x0145DC48};
inline constexpr Address RVA_VTBL_SPITTER_LOGIC_MOD        {0x01461188, 0x014600B8};
inline constexpr Address RVA_VTBL_THUG_LOGIC_MOD           {0x01464968, 0x01463898};
inline constexpr Address RVA_VTBL_VOLATILE_MOD             {0x01469DA8, 0x01468CD8};
inline constexpr Address RVA_GAME_PLAYER_TELEPORT          {0x00929440, 0x00929300};
inline constexpr Address kRvaModelObjectRtti               {0x01CC50C0, 0x01CC4010};
inline constexpr Address kRvaGameIatMalloc                 {0x0137A3D8, 0x013793D8};
inline constexpr Address kRvaGiveItem                      {0x00BAE930, 0x00BADDD0};
inline constexpr Address RVA_ENGINE_GLOBAL_RENDERER        {0x00A3F3C0, 0x00A3AAF0};
inline constexpr Address kRvaInitGameScript                {0x00229280, 0x00228D30};
} // namespace YamatoProfile
