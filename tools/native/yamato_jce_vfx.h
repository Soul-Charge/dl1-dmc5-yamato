#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <d3d11.h>
#include <cstdint>
#include "engine_types.h"

namespace YamatoJceVfx {

using FnD3DCompile = HRESULT (WINAPI*)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*,
                                       LPCSTR, LPCSTR, UINT, UINT, ID3DBlob**, ID3DBlob**);

// Borrowed GPU resource view provided by yamato_renderer.cpp (non-owning)
struct SharedResources {
    ID3D11Device*             dev           = nullptr;
    ID3D11DeviceContext*      ctx           = nullptr;
    ID3D11RenderTargetView*   rtv           = nullptr;
    ID3D11DepthStencilView*   activeDSV     = nullptr;
    ID3D11ShaderResourceView* sceneCopySRV  = nullptr;
    ID3D11ShaderResourceView* beforeDomainSRV = nullptr;
    ID3D11ShaderResourceView* sceneDepthSRV = nullptr;
    ID3D11ShaderResourceView* fallbackDepth = nullptr;

    ID3D11ShaderResourceView* srvFractal    = nullptr; // slot 2:  pl0300_fractal (top half v in [0, 0.48])
    ID3D11ShaderResourceView* srvSmoke      = nullptr; // slot 1:  smoke_0002 (8x8 flipbook, A)
    ID3D11ShaderResourceView* srvRing0009   = nullptr; // slot 4:  light_ring_0009 (A)
    ID3D11ShaderResourceView* srvLens0042   = nullptr; // slot 5:  light_lens_0042 (A)
    ID3D11ShaderResourceView* srvGlint0005  = nullptr; // slot 7:  light_glint_0005 (A)
    ID3D11ShaderResourceView* srvCrystal0   = nullptr; // slot 9:  crystal_0000 (8x4 flipbook, RGB+A)
    ID3D11ShaderResourceView* srvCrystal1   = nullptr; // slot 0:  crystal_0001 (8x2 flipbook, RGB+A)
    ID3D11ShaderResourceView* srvGlass0000  = nullptr; // slot 10: glass_0000
    ID3D11ShaderResourceView* srvElec0001   = nullptr; // slot 11: electrical_0001 (8x8 flipbook, A)
    ID3D11ShaderResourceView* srvDebrisAlb  = nullptr; // slot 12: glass_debris_alb
    ID3D11ShaderResourceView* srvCaustics   = nullptr; // slot 22: water_caustics (8x4 flipbook, A!)
    ID3D11ShaderResourceView* srvMagicFog   = nullptr; // slot 23: tex_03_magic_001_0001 (8x8 flipbook, A!)
    ID3D11ShaderResourceView* srvGlassNrm   = nullptr; // slot 24: glass_debris_nrm

    ID3D11Buffer*             vbPipe        = nullptr; // YFX1 mesh 9:  50-ring polar disc/pipe
    ID3D11Buffer*             ibPipe        = nullptr;
    UINT                      pipeIdxCnt    = 0;

    ID3D11Buffer*             vbElec[2]     = {};      // YFX1 mesh 10..11: 3D branching electric arcs
    ID3D11Buffer*             ibElec[2]     = {};
    UINT                      elecIdxCnt[2] = {};

    ID3D11Buffer*             vbDebris[8]   = {};      // YFX1 mesh 1..8: Capcom fractured glass debris
    ID3D11Buffer*             ibDebris[8]   = {};
    UINT                      debrisIdxCnt[8] = {};
    bool                      debrisReady   = false;

    ID3D11InputLayout*        ilMesh3D      = nullptr; // POSITION(3) + NORMAL(3) + TEXCOORD(2)
    ID3D11BlendState*         blendAlpha    = nullptr;
    ID3D11BlendState*         blendAdd      = nullptr;
    ID3D11RasterizerState*    rsNoCull      = nullptr;
    ID3D11DepthStencilState*  dssNoDepth    = nullptr;
    ID3D11DepthStencilState*  dss3DReadOnly = nullptr;
    ID3D11SamplerState*       sampWrap      = nullptr;
    ID3D11SamplerState*       sampClamp     = nullptr;

    float                     screenW       = 1920.0f;
    float                     screenH       = 1080.0f;
    bool                      rtvIsSrgb     = false;
    bool                      hasSceneDepth = false;
    bool                      hasOccluders = false; // includes hardware-only scene DSV
};

bool Init(ID3D11Device* dev, FnD3DCompile fnCompile);
void Shutdown();

// Pass 1E (pre-GrabPass, world depth active): Phase 1 5-layer 3D ice-blue domain expansion + Phase 2 magic circle & burst cloud
void RenderWorldPrePost(const RenderFrameSnapshot& snap, const SharedResources& r);

// Pass 1F (post-GrabPass): Fullscreen optical post (RGB oil-film, midnight void, BSP 3D spatial refraction planes, Noto starburst)
// followed by Phase 3 true-3D spatial slash storm (depth-tested on top of midnight void!) and Phase 4-5 true-3D mirror shards
void RenderPostAndSpatial3D(const RenderFrameSnapshot& snap, const SharedResources& r);

} // namespace YamatoJceVfx
