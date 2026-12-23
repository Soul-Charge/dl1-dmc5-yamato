#include "../native/ui_language.h"
#include "../native/epic_locale.h"
#include <cassert>
#include <cstdio>

int main() {
    assert(UseChineseFor("Auto", "schinese"));
    assert(UseChineseFor("Auto", "tchinese"));
    assert(!UseChineseFor("Auto", "english"));
    assert(!UseChineseFor("Auto", "japanese"));
    assert(!UseChineseFor("Auto", nullptr));
    assert(UseChineseFor("Chinese", "english"));
    assert(UseChineseFor("chinese", nullptr));
    assert(!UseChineseFor("English", "schinese"));
    assert(!UseChineseFor("ENGLISH", "tchinese"));
    assert(UseChineseFor("", "schinese"));
    assert(UseChineseFor("invalid", "tchinese"));
    using namespace EpicLocale;
    char id[3] = {};
    char state[0x490] = {};
    uintptr_t game[] = {0, reinterpret_cast<uintptr_t>(state)};
    uintptr_t ptr = reinterpret_cast<uintptr_t>(game);
    const auto slot = reinterpret_cast<uintptr_t>(&ptr);
    assert(Read(0, id) == Source::Windows);
    assert(Read(slot, id) == Source::Windows && Chinese(id, true) && !Chinese(id, false));
    std::memcpy(state + 0x480, "Tw", 3);
    assert(Read(slot, id) == Source::Default && Chinese(id, false));
    std::memcpy(state + 0x450, "En", 3);
    assert(Read(slot, id) == Source::Game && !Chinese(id, true));
    std::memcpy(state + 0x450, "cn", 3);
    assert(Read(slot, id) == Source::Game && Chinese(id, false));
    std::memcpy(state + 0x450, "!!!", 3);
    assert(Read(slot, id) == Source::Windows && !*id);
    assert(Chinese("Zh", false) && !Chinese("Fr", true));
    std::puts("UI language: 18 tests passed");
}
