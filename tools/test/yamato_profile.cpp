// Offline fixture test. Pass Steam and Epic directories, in that order.
// The DLLs are read as data only.
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#include "../native/yamato_profile.h"
#include <cassert>
#include <cstdio>
using namespace YamatoProfile;

int wmain(int argc, wchar_t** argv) {
    if (argc != 3) return 2;
    std::string engines[2], games[2];
    for (int i = 0; i < 2; ++i) {
        const std::wstring dir = argv[i+1];
        auto start = GetTickCount64();
        engines[i] = FileHash((dir + L"/engine_x64_rwdi.dll").c_str());
        games[i] = FileHash((dir + L"/gamedll_x64_rwdi.dll").c_str());
        active = Identify(engines[i], games[i]);
        std::printf("%s (%llu ms)\n", Name(active), GetTickCount64() - start);
        assert(active == (i ? Build::Epic155 : Build::Steam155));
        assert(RVA_GAME_WMC_ON_ACTION.get() == (i ? 0xDB2BC0 : 0xDB3720));
        assert(RVA_ENGINE_ANIM_UPDATE.get() == (i ? 0xDEE60 : 0xDF280));
        assert(kRvaGiveItem.get() == (i ? 0xBADDD0 : 0xBAE930));
        assert(RVA_GAME_SCREENID_INGAME.get() == (i ? 0x1BA6740 : 0x1BA7740));
    }
    assert(Identify(engines[0], games[1]) == Build::Unknown);
    assert(Identify(engines[1], games[0]) == Build::Unknown);
    assert(Identify(ModuleHash(nullptr), games[0]) == Build::Unknown);
    assert(Identify(engines[1], "") == Build::Unknown);
    assert(Identify(engines[0], games[0] + "0") == Build::Unknown);
    assert(kRvaGiveItem.forBuild(Build::Unknown) == 0);
    std::puts("PASS: Steam, Epic, mixed, missing and unknown");
    return 0;
}
