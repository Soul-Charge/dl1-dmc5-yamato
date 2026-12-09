#pragma once
#include <string>
#include "yamato_portal_vfx_shaders_p1.h"
#include "yamato_portal_vfx_shaders_p2.h"

namespace YamatoPortalVfx {

inline const char* GetPortalWorldHlsl() {
    static const std::string s = std::string(kPortalWorldPart1) + "\n" + kPortalWorldPart2;
    return s.c_str();
}
inline const char* GetPortalOverlayHlsl() { return kPortalOverlayHlsl; }
inline const char* GetPortalBloomHlsl() { return kPortalBloomHlsl; }

#define kPortalWorldHlsl (::YamatoPortalVfx::GetPortalWorldHlsl())
#define kPortalOverlayHlsl (::YamatoPortalVfx::GetPortalOverlayHlsl())
#define kPortalBloomHlsl (::YamatoPortalVfx::GetPortalBloomHlsl())

} // namespace YamatoPortalVfx
