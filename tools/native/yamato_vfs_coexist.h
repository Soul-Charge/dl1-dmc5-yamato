#pragma once

namespace YamatoVfsCoexist {

struct LiveScriptProbe {
    bool checked        = false;
    bool yamatoSndGrp   = false;
    bool yamatoInvDef   = false;
    bool yamatoValidId  = false;
    bool mgrrSndGrp     = false;
    bool mgrrInvDef     = false;
    bool mgrrValidId    = false;
    bool hookInstalled  = false;
    bool hookFired      = false;
    bool overlayMounted = false;
};

void InstallEarlyHook(const char* gameDir);
void UninstallEarlyHook();
LiveScriptProbe ProbeLiveVfs(bool checkMgrr);

} // namespace YamatoVfsCoexist
