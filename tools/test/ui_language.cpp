#include "../native/ui_language.h"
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
    std::puts("UI language: 11 tests passed");
}
