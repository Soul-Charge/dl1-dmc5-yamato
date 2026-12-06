#pragma once
#include "engine_types.h"

namespace YamatoScabbard {

void Init(uintptr_t engineBase, uintptr_t gameBase);

// Main-thread per-frame lifecycle & 1P attachment tick.
// Attaches non-serializable native ModelObject ("dmc5_yamato_scabbard.msh") to 1P fppModel's
// L_HandHolder bone, mirroring main-hand wpnModel's LocalXform (invHolder), LocalScale,
// 1P FPP COFlags (0x80 | 0x58000 | 0x100000), and MeshColor[0].
// Immediately hides & detaches when unequipped, in menus, in cutscenes/freezes, or unloading.
void Tick(void* player,
          void* fppModel,
          void* wpnModel,
          bool shouldRender1P,
          double nowSec);

void ForceHideAndReset();
void Shutdown();

} // namespace YamatoScabbard
