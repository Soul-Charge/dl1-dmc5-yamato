#pragma once
#include "engine_types.h"
#include <cstdint>

namespace YamatoShrine {

void Init(uintptr_t engineBase, uintptr_t gameBase);

void Tick(void* player,
          bool holdingYamato,
          bool hasCamera,
          const Vec3& camPos,
          const Vec3& camFwd,
          bool menuBlocked,
          bool fgOk,
          double nowSec,
          bool& outPromptActive,
          Vec3& outPromptWorldPos,
          void (*onPickupSfx)());

void Shutdown();

} // namespace YamatoShrine
