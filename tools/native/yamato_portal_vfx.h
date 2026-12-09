#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <d3d11.h>

#include "yamato_jce_vfx.h"

// ============================================================================
// YamatoPortalVfx — DMC5 "Astroid black hole" dimension-portal VFX renderer.
//
// World passes (Shader A + Shader B) and one fullscreen overlay (Shader C):
//   A) VS_World + PS_PortalMain   : 6.2m x 3.8m double-sided world quad, two passes
//                                  (blendAlpha: refraction shell + abyss parallax fog,
//                                   blendAdd: tilted slash cracks + overcharge whitening
//                                   + 14Hz quantized tri-step arc ring + corner whiskers
//                                   + edge cold smoke sparks)
//   B) VS_World + PS_PortalGround : 6.0m x 4.8m additive ground projection at y - 1.38m
//   C) VS_Fullscreen + PS_PortalOverlay : warp vignette + hold progress bar
//
// All GPU resources are non-owning views borrowed from YamatoJceVfx::SharedResources.
// ============================================================================

namespace YamatoPortalVfx {

enum PortalPhase {
    kPhaseIdle           = RenderFrameSnapshot::kPortalPhaseIdle,
    kPhaseHold3s         = RenderFrameSnapshot::kPortalPhaseHold3s,
    kPhaseSlashV         = RenderFrameSnapshot::kPortalPhaseSlashV,
    kPhaseSlashH         = RenderFrameSnapshot::kPortalPhaseSlashH,
    kPhaseOvercharge     = RenderFrameSnapshot::kPortalPhaseOvercharge,
    kPhaseTearOpen       = RenderFrameSnapshot::kPortalPhaseTearOpen,
    kPhaseOpenStable     = RenderFrameSnapshot::kPortalPhaseOpenStable,
    kPhaseWarpTransition = RenderFrameSnapshot::kPortalPhaseWarpTransition,
    kPhaseExitOpen       = RenderFrameSnapshot::kPortalPhaseExitOpen,
    kPhaseCollapse       = RenderFrameSnapshot::kPortalPhaseCollapse
};

using PortalRenderState = RenderFrameSnapshot::PortalRenderStateData;

bool Init(ID3D11Device* dev, YamatoJceVfx::FnD3DCompile fnCompile);
void Shutdown();

// Draws world-space portal quad (alpha pass, then additive pass) and the ground projection.
void RenderWorld(const YamatoJceVfx::SharedResources& r, const PortalRenderState& st,
                 const float viewProj[16], const float camPos[3],
                 const float camRight[3], const float camUp[3]);

// Draws fullscreen warp vignette/arc ring and the 3s charge progress bar.
void RenderScreenOverlay(const YamatoJceVfx::SharedResources& r, const PortalRenderState& st);

} // namespace YamatoPortalVfx
