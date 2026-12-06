#pragma once
#include "engine_types.h"

namespace YamatoScabbard {

void Init(uintptr_t engineBase, uintptr_t gameBase);

// Main-thread per-frame lifecycle & 1P same-origin attachment tick.
// Attaches non-serializable native ModelObject ("dmc5_yamato_scabbard.msh") directly to
// main-hand 1P wpnModel via IControlObject::AttachChild (LocalXform = Identity + coaxial +Y slide,
// LocalScale = 1, mirroring 1P FPP COFlags & MeshColor[0]) so blade and scabbard share the
// exact same 1P world matrix, camera inertia, and movement noise with zero floating or clipping.
void Tick(void* player,
          void* wpnModel,
          bool shouldRender1P,
          float slideOutMeters,
          bool hideForFullSwing,
          double nowSec);

void ForceHideAndReset();
void Shutdown();

} // namespace YamatoScabbard
