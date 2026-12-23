#pragma once
#include "yamato_addresses.h"
#include <windows.h>
#include <wincrypt.h>
#include <string>
#include <vector>

namespace YamatoProfile {
inline const char* Name(Build b) {
    if (b == Build::Steam155) return "Steam-1.55";
    if (b == Build::Epic155) return "Epic-1.55";
    return "unknown";
}

// The EXE version is identical. Identify the actual loaded files, never a
// guessed install folder or a storefront marker. Do not load a second DLL.
inline std::string FileHash(const wchar_t* path) {
    std::vector<BYTE> chunk(128 * 1024);
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) return {};
    HCRYPTPROV provider = 0;
    HCRYPTHASH hash = 0;
    bool ok = CryptAcquireContextW(&provider, nullptr, nullptr, PROV_RSA_AES, CRYPT_VERIFYCONTEXT) &&
              CryptCreateHash(provider, CALG_SHA_256, 0, 0, &hash);
    while (ok) {
        DWORD count = 0;
        ok = ReadFile(file, chunk.data(), static_cast<DWORD>(chunk.size()), &count, nullptr);
        if (!ok || !count) break;
        ok = CryptHashData(hash, chunk.data(), count, 0);
    }
    BYTE digest[32];
    DWORD size = sizeof(digest);
    ok = ok && CryptGetHashParam(hash, HP_HASHVAL, digest, &size, 0) && size == sizeof(digest);
    if (hash) CryptDestroyHash(hash);
    if (provider) CryptReleaseContext(provider, 0);
    CloseHandle(file);
    if (!ok) return {};
    const char* digits = "0123456789ABCDEF";
    std::string out;
    for (BYTE byte : digest) {
        out += digits[byte >> 4];
        out += digits[byte & 15];
    }
    return out;
}

inline std::string ModuleHash(HMODULE module) {
    if (!module) return {};
    std::vector<wchar_t> path(32768);
    DWORD n = GetModuleFileNameW(module, path.data(), static_cast<DWORD>(path.size()));
    return n && n < path.size() ? FileHash(path.data()) : std::string{};
}

inline Build Identify(const std::string& engine, const std::string& game) {
    if (engine == "24C8BC14D65EFE282E4CDAE678D0230D71167AFA37F8611715E5084F9733B361" &&
        game == "76F20D27C45C0B807D2F099022AD0ABC42CA90A8ADE7F761641518AF346D26A0")
        return Build::Steam155;
    if (engine == "4B3FFF9E83884A9BCFAAEFFE28A5E06EA0FDC4A7F3E5008CAFB54179D9F15D19" &&
        game == "A37265E56A77924CF23211C1C3AB27CDCBC5DB399AE4329BCDF3900962B60073")
        return Build::Epic155;
    return Build::Unknown;
}
} // namespace YamatoProfile
