#pragma once
#include <windows.h>
#include <cstdint>
#include <cstring>

namespace EpicLocale {
// Epic 1.55 only. Three GetLocaleID callers use this IGame slot. Mirror the
// getter's two inline fields without allocating a game-owned ttl::string.
inline constexpr uintptr_t GameSlot = 0x01C109D8;
enum class Source { Windows, Default, Game };
inline const char* Name(Source s) {
    return s == Source::Game ? "Epic" : s == Source::Default ? "EpicDefault" : "Windows";
}

template<class T>
inline bool Copy(uintptr_t address, T& value) {
    SIZE_T copied = 0;
    return address && ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(address),
                                       &value, sizeof(value), &copied) && copied == sizeof(value);
}

inline bool Letter(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

inline Source Read(uintptr_t slot, char (&result)[3]) {
    result[0] = 0;
    uintptr_t game = 0, state = 0;
    if (!Copy(slot, game) || !game || !Copy(game + 8, state) || !state) return Source::Windows;
    char id[3] = {};
    if (!Copy(state + 0x450, id)) return Source::Windows;
    const bool useDefault = !id[0];
    if (useDefault && !Copy(state + 0x480, id)) return Source::Windows;
    if (!Letter(id[0]) || !Letter(id[1]) || id[2]) return Source::Windows;
    std::memcpy(result, id, sizeof(id));
    return useDefault ? Source::Default : Source::Game;
}

inline bool Chinese(const char* id, bool windowsChinese) {
    if (!*id) return windowsChinese;
    return !_stricmp(id, "Cn") || !_stricmp(id, "Tw") || !_stricmp(id, "Zh");
}
} // namespace EpicLocale
