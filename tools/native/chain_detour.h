#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <cstdint>
#include <cstring>

// Chainable x86_64 inline detour engine for multi-mod DLL coexistence.
// Supports TWO clean installation modes:
//   1. Vanilla Prologue Mode: verifies expectedSig, copies stolenLen (>= 14) non-RIP-relative
//      instructions to an executable trampoline, and writes FF 25 00 00 00 00 <detour>.
//   2. Chained Detour Mode: if another mod DLL (e.g. avifil32.dll or winmm.dll) has ALREADY
//      installed an absolute indirect jump (FF 25 00 00 00 00 <prevDetour>) at target,
//      chains cleanly ahead of <prevDetour> by storing prevDetour as Original() and atomically
//      updating the 8-byte jump destination at target + 6!
class ChainDetour64 {
public:
    bool Install(void* target, void* detour, size_t stolenLen,
                 const uint8_t* expectedSig = nullptr, size_t sigLen = 0,
                 bool allowChain = true) {
        if (installed_ || !target || !detour || stolenLen < 14 || stolenLen > 32)
            return false;

        auto* bytes = reinterpret_cast<uint8_t*>(target);

        // Mode 2: Chain onto an already-installed FF 25 00 00 00 00 <addr64> detour
        if (allowChain &&
            bytes[0] == 0xFF && bytes[1] == 0x25 &&
            bytes[2] == 0x00 && bytes[3] == 0x00 &&
            bytes[4] == 0x00 && bytes[5] == 0x00) {
            uint64_t prevDst = 0;
            std::memcpy(&prevDst, bytes + 6, sizeof(uint64_t));
            if (prevDst >= 0x10000ULL && prevDst < 0x00007FFFFFFFFFFFULL &&
                prevDst != reinterpret_cast<uint64_t>(detour)) {
                DWORD oldProt = 0;
                if (!VirtualProtect(bytes + 6, sizeof(uint64_t), PAGE_EXECUTE_READWRITE, &oldProt))
                    return false;
                uint64_t newDst = reinterpret_cast<uint64_t>(detour);
                InterlockedExchange64(reinterpret_cast<volatile LONG64*>(bytes + 6),
                                      static_cast<LONG64>(newDst));
                VirtualProtect(bytes + 6, sizeof(uint64_t), oldProt, &oldProt);
                FlushInstructionCache(GetCurrentProcess(), bytes, 14);

                target_ = bytes;
                chainedPrev_ = prevDst;
                chainedMode_ = true;
                installed_ = true;
                return true;
            }
        }

        // Mode 1: Vanilla prologue verification + trampoline
        if (expectedSig && sigLen > 0) {
            if (std::memcmp(bytes, expectedSig, sigLen) != 0)
                return false;
        }

        target_ = bytes;
        stolenLen_ = stolenLen;
        std::memcpy(origBytes_, target_, stolenLen_);

        trampoline_ = reinterpret_cast<uint8_t*>(
            VirtualAlloc(nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
        if (!trampoline_)
            return false;

        std::memcpy(trampoline_, origBytes_, stolenLen_);
        uint8_t* jmpBack = trampoline_ + stolenLen_;
        jmpBack[0] = 0xFF;
        jmpBack[1] = 0x25;
        uint32_t zero = 0;
        std::memcpy(jmpBack + 2, &zero, 4);
        uint64_t backAddr = reinterpret_cast<uint64_t>(target_ + stolenLen_);
        std::memcpy(jmpBack + 6, &backAddr, 8);
        FlushInstructionCache(GetCurrentProcess(), trampoline_, 64);

        DWORD oldProt = 0;
        if (!VirtualProtect(target_, stolenLen_, PAGE_EXECUTE_READWRITE, &oldProt)) {
            VirtualFree(trampoline_, 0, MEM_RELEASE);
            trampoline_ = nullptr;
            return false;
        }

        uint8_t patch[32];
        std::memset(patch, 0x90, stolenLen_);
        patch[0] = 0xFF;
        patch[1] = 0x25;
        std::memcpy(patch + 2, &zero, 4);
        uint64_t dstAddr = reinterpret_cast<uint64_t>(detour);
        std::memcpy(patch + 6, &dstAddr, 8);

        std::memcpy(target_, patch, stolenLen_);
        VirtualProtect(target_, stolenLen_, oldProt, &oldProt);
        FlushInstructionCache(GetCurrentProcess(), target_, stolenLen_);

        chainedMode_ = false;
        installed_ = true;
        return true;
    }

    void Uninstall() {
        if (!installed_ || !target_) return;
        if (chainedMode_) {
            DWORD oldProt = 0;
            if (VirtualProtect(target_ + 6, sizeof(uint64_t), PAGE_EXECUTE_READWRITE, &oldProt)) {
                InterlockedExchange64(reinterpret_cast<volatile LONG64*>(target_ + 6),
                                      static_cast<LONG64>(chainedPrev_));
                VirtualProtect(target_ + 6, sizeof(uint64_t), oldProt, &oldProt);
                FlushInstructionCache(GetCurrentProcess(), target_, 14);
            }
            chainedPrev_ = 0;
            chainedMode_ = false;
            installed_ = false;
            return;
        }

        DWORD oldProt = 0;
        if (VirtualProtect(target_, stolenLen_, PAGE_EXECUTE_READWRITE, &oldProt)) {
            std::memcpy(target_, origBytes_, stolenLen_);
            VirtualProtect(target_, stolenLen_, oldProt, &oldProt);
            FlushInstructionCache(GetCurrentProcess(), target_, stolenLen_);
        }
        if (trampoline_) {
            VirtualFree(trampoline_, 0, MEM_RELEASE);
            trampoline_ = nullptr;
        }
        installed_ = false;
    }

    template <typename Fn>
    Fn Original() const {
        if (chainedMode_) {
            return reinterpret_cast<Fn>(chainedPrev_);
        }
        return reinterpret_cast<Fn>(trampoline_);
    }

    bool IsInstalled() const { return installed_; }
    bool IsChained() const { return chainedMode_; }

private:
    uint8_t* target_ = nullptr;
    uint8_t* trampoline_ = nullptr;
    uint8_t origBytes_[32] = {};
    uint64_t chainedPrev_ = 0;
    size_t stolenLen_ = 0;
    bool chainedMode_ = false;
    bool installed_ = false;
};
