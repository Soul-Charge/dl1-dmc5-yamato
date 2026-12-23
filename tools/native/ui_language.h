#pragma once
#include <cstring>

// Steam language identifiers are independent of the Windows display language.
inline bool UseChineseFor(const char* setting, const char* game) {
    if (!_stricmp(setting, "Chinese")) return true;
    if (!_stricmp(setting, "English")) return false;
    return game && (!_stricmp(game, "schinese") || !_stricmp(game, "tchinese"));
}

bool ShouldUseChineseUi();
void RefreshUiLanguage();

template<typename Char>
inline const Char* UiText(const Char* zh, const Char* en) {
    return ShouldUseChineseUi() ? zh : en;
}
