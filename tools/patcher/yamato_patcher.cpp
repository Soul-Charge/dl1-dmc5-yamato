// yamato_patcher.cpp
// Multi-mod lossless incremental container patcher (YMTP) for DL1 x DMC5 Vergil Yamato.
//
// Solves the multi-mod coexistence problem: unlike first-generation patchers that rebuild from
// .backup-vanilla (wiping out MGRR HF Blades or other container mods), yamato_patcher inspects
// the LIVE active containers (.rpack RP6L and optimized_dx11.mp ABDM), preserves all foreign mod
// entries 100% intact, snapshots .backup-pre-yamato before first Yamato injection, and performs
// Zero-Shift tail append / sorted index merging directly on top of the active container state.
//
// Supported CLI workflows:
//   1. Multi-target bundle install / status / uninstall (primary end-user & installer interface):
//        yamato_patcher.exe --install   <dl1_dir> <bundle.ymtp>
//        yamato_patcher.exe --uninstall <dl1_dir>
//        yamato_patcher.exe --status    <dl1_dir> <bundle.ymtp>
//   2. Bundle assembly & single-container helpers (for build/release scripts & automated tests):
//        yamato_patcher.exe --pack-bundle <out_bundle.ymtp> [?]rel_path=single.ymtp ...
//        yamato_patcher.exe check   <single.ymtp> <target_file>
//        yamato_patcher.exe build   <single.ymtp> <base_src> <out_file>
//        yamato_patcher.exe apply   <single.ymtp> <target_file>
//        yamato_patcher.exe restore <target_file>
//
// Binary formats:
//   - YMTP Bundle v1 (magic "YMTP", version=1, format=0, 44-byte header + SHA-256 verified body):
//       u32 target_count, followed by target_count entries:
//         u16 rel_path_len + UTF-8 rel_path (e.g. "DW\\Data\\weapons_PC.rpack")
//         u8  container_format (1 = RP6L_DYNAMIC, 2 = ABDM_DYNAMIC)
//         u8  target_flags     (bit 0 = OPTIONAL_TARGET, e.g. DLC17 wasteland_PC.rpack)
//         u32 spec_body_len    + raw spec_body bytes
//   - YMTP Single v2 (magic "YMTP", version=2, format=1|2, 120-byte header + SHA-256 verified spec_body)

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <zlib.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwctype>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace {

constexpr uint32_t kAbdmCrcSeed = 0x811C9DC5u;

// ==================== Minimal Streaming SHA-256 ====================
struct Sha256Ctx {
    uint32_t state[8];
    uint64_t bitlen;
    uint8_t data[64];
    size_t datalen;
};

static const uint32_t kSha256K[64] = {
    0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
    0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
    0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
    0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
    0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
    0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
    0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
    0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u
};

inline uint32_t rotr32(uint32_t x, uint32_t n) { return (x >> n) | (x << (32 - n)); }

void sha256_transform(Sha256Ctx& ctx, const uint8_t data[64]) {
    uint32_t m[64];
    for (int i = 0, j = 0; i < 16; ++i, j += 4) {
        m[i] = (uint32_t(data[j]) << 24) | (uint32_t(data[j + 1]) << 16) |
               (uint32_t(data[j + 2]) << 8) | uint32_t(data[j + 3]);
    }
    for (int i = 16; i < 64; ++i) {
        uint32_t s0 = rotr32(m[i - 15], 7) ^ rotr32(m[i - 15], 18) ^ (m[i - 15] >> 3);
        uint32_t s1 = rotr32(m[i - 2], 17) ^ rotr32(m[i - 2], 19) ^ (m[i - 2] >> 10);
        m[i] = m[i - 16] + s0 + m[i - 7] + s1;
    }
    uint32_t a = ctx.state[0], b = ctx.state[1], c = ctx.state[2], d = ctx.state[3];
    uint32_t e = ctx.state[4], f = ctx.state[5], g = ctx.state[6], h = ctx.state[7];
    for (int i = 0; i < 64; ++i) {
        uint32_t S1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t temp1 = h + S1 + ch + kSha256K[i] + m[i];
        uint32_t S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t temp2 = S0 + maj;
        h = g; g = f; f = e; e = d + temp1;
        d = c; c = b; b = a; a = temp1 + temp2;
    }
    ctx.state[0] += a; ctx.state[1] += b; ctx.state[2] += c; ctx.state[3] += d;
    ctx.state[4] += e; ctx.state[5] += f; ctx.state[6] += g; ctx.state[7] += h;
}

void sha256_init(Sha256Ctx& ctx) {
    ctx.datalen = 0;
    ctx.bitlen = 0;
    ctx.state[0] = 0x6a09e667u; ctx.state[1] = 0xbb67ae85u;
    ctx.state[2] = 0x3c6ef372u; ctx.state[3] = 0xa54ff53au;
    ctx.state[4] = 0x510e527fu; ctx.state[5] = 0x9b05688cu;
    ctx.state[6] = 0x1f83d9abu; ctx.state[7] = 0x5be0cd19u;
}

void sha256_update(Sha256Ctx& ctx, const void* raw, size_t len) {
    const uint8_t* p = static_cast<const uint8_t*>(raw);
    if (ctx.datalen > 0) {
        size_t need = 64 - ctx.datalen;
        if (len < need) {
            std::memcpy(ctx.data + ctx.datalen, p, len);
            ctx.datalen += len;
            return;
        }
        std::memcpy(ctx.data + ctx.datalen, p, need);
        sha256_transform(ctx, ctx.data);
        ctx.bitlen += 512;
        p += need;
        len -= need;
        ctx.datalen = 0;
    }
    while (len >= 64) {
        sha256_transform(ctx, p);
        ctx.bitlen += 512;
        p += 64;
        len -= 64;
    }
    if (len > 0) {
        std::memcpy(ctx.data, p, len);
        ctx.datalen = len;
    }
}

void sha256_final(Sha256Ctx& ctx, uint8_t hash[32]) {
    size_t i = ctx.datalen;
    ctx.bitlen += uint64_t(ctx.datalen) * 8;
    ctx.data[i++] = 0x80;
    if (i > 56) {
        std::memset(ctx.data + i, 0, 64 - i);
        sha256_transform(ctx, ctx.data);
        i = 0;
    }
    std::memset(ctx.data + i, 0, 56 - i);
    for (int b = 0; b < 8; ++b) {
        ctx.data[63 - b] = uint8_t((ctx.bitlen >> (b * 8)) & 0xFF);
    }
    sha256_transform(ctx, ctx.data);
    for (int j = 0; j < 8; ++j) {
        hash[j * 4 + 0] = uint8_t((ctx.state[j] >> 24) & 0xFF);
        hash[j * 4 + 1] = uint8_t((ctx.state[j] >> 16) & 0xFF);
        hash[j * 4 + 2] = uint8_t((ctx.state[j] >> 8) & 0xFF);
        hash[j * 4 + 3] = uint8_t(ctx.state[j] & 0xFF);
    }
}

void sha256_buffer(const void* data, size_t len, uint8_t out[32]) {
    Sha256Ctx ctx;
    sha256_init(ctx);
    if (len > 0) sha256_update(ctx, data, len);
    sha256_final(ctx, out);
}

std::string hex_short(const uint8_t h[32]) {
    char buf[17];
    for (int i = 0; i < 8; ++i) std::snprintf(buf + i * 2, 3, "%02x", h[i]);
    buf[16] = 0;
    return std::string(buf);
}

uint32_t abdm_hash_bytes(const void* data, size_t len) {
    uLong c = crc32(static_cast<uLong>(kAbdmCrcSeed),
                    reinterpret_cast<const Bytef*>(data),
                    static_cast<uInt>(len));
    return static_cast<uint32_t>(c & 0xFFFFFFFFu);
}

// ==================== String, Path & Yamato Marker Helpers ====================
std::string to_lower_ascii(const std::string& s) {
    std::string r = s;
    for (char& ch : r) {
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    }
    return r;
}

// Identifies Yamato-owned logicals, FX sequences, AnimScript tracks, and ABDM strings.
// Foreign mod identifiers (e.g., MGR_HF_*, mgr_hf_*, _mgrblade_, _mgrmura_) return FALSE
// so they are treated as part of the valid pre-Yamato base state and preserved 100% intact.
bool is_yamato_identifier(const std::string& s) {
    std::string low = to_lower_ascii(s);
    return low.find("dmcyamato") != std::string::npos ||
           low.find("dmc5_") != std::string::npos ||
           low.find("dmc_yamato") != std::string::npos ||
           low.find("yamato_jc") != std::string::npos ||
           low.find("yamato_mirage") != std::string::npos;
}

std::string wide_to_utf8(const std::wstring& ws) {
    if (ws.empty()) return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, ws.data(), static_cast<int>(ws.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return std::string();
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, ws.data(), static_cast<int>(ws.size()), &out[0], n, nullptr, nullptr);
    return out;
}

std::wstring utf8_to_wide(const std::string& s) {
    if (s.empty()) return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return std::wstring();
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), &out[0], n);
    return out;
}

bool normalize_safe_rel_path(const std::string& rawRel, std::wstring& outRelW, std::string& outRelNorm) {
    if (rawRel.empty()) return false;
    std::string norm = rawRel;
    for (char& c : norm) {
        if (c == '/') c = '\\';
    }
    while (!norm.empty() && norm.front() == '\\') norm.erase(norm.begin());
    if (norm.empty() || norm.find(':') != std::string::npos || norm.find("..") != std::string::npos) {
        return false;
    }
    outRelNorm = norm;
    outRelW = utf8_to_wide(norm);
    return !outRelW.empty();
}

std::wstring join_win_path(const std::wstring& dir, const std::wstring& rel) {
    if (dir.empty()) return rel;
    wchar_t back = dir.back();
    if (back == L'\\' || back == L'/') return dir + rel;
    return dir + L"\\" + rel;
}

bool ends_with_w(const std::wstring& s, const std::wstring& suffix) {
    if (s.size() < suffix.size()) return false;
    return _wcsicmp(s.c_str() + (s.size() - suffix.size()), suffix.c_str()) == 0;
}

// ==================== File & Zlib Helpers ====================
bool file_exists_w(const std::wstring& path) {
    DWORD attr = GetFileAttributesW(path.c_str());
    return (attr != INVALID_FILE_ATTRIBUTES) && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

bool dir_exists_w(const std::wstring& path) {
    DWORD attr = GetFileAttributesW(path.c_str());
    return (attr != INVALID_FILE_ATTRIBUTES) && ((attr & FILE_ATTRIBUTE_DIRECTORY) != 0);
}

bool get_file_size_w(const std::wstring& path, uint64_t& outSize) {
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad)) return false;
    outSize = (uint64_t(fad.nFileSizeHigh) << 32) | uint64_t(fad.nFileSizeLow);
    return true;
}

void cleanup_temp_artifact(const std::wstring& tmpPath) {
    DeleteFileW(tmpPath.c_str());
}

bool atomic_replace_with_retry(const std::wstring& src, const std::wstring& dst) {
    for (int attempt = 0; attempt < 10; ++attempt) {
        if (MoveFileExW(src.c_str(), dst.c_str(), MOVEFILE_REPLACE_EXISTING)) {
            return true;
        }
        DWORD err = GetLastError();
        if (err != ERROR_SHARING_VIOLATION && err != ERROR_ACCESS_DENIED && err != ERROR_LOCK_VIOLATION) {
            std::printf("[ERR] MoveFileExW failed (win32=%lu)\n", (unsigned long)err);
            return false;
        }
        Sleep(100);
    }
    std::printf("[ERR] MoveFileExW failed after retries (win32=%lu)\n", (unsigned long)GetLastError());
    return false;
}

bool copy_file_verified(const std::wstring& src, const std::wstring& dst, uint64_t expectedSz) {
    FILE* fi = _wfopen(src.c_str(), L"rb");
    if (!fi) {
        std::printf("[ERR] Cannot open source for backup (errno=%d win32=%lu)\n", errno, (unsigned long)GetLastError());
        return false;
    }
    std::wstring tmp = dst + L".tmp-ymt-copy";
    FILE* fo = _wfopen(tmp.c_str(), L"wb");
    if (!fo) {
        std::printf("[ERR] Cannot open backup temp file for write (errno=%d win32=%lu)\n", errno, (unsigned long)GetLastError());
        std::fclose(fi);
        return false;
    }
    const size_t kBufSz = 4 * 1024 * 1024;
    std::vector<uint8_t> buf(kBufSz);
    uint64_t total = 0;
    while (true) {
        size_t n = std::fread(buf.data(), 1, kBufSz, fi);
        if (n > 0) {
            if (std::fwrite(buf.data(), 1, n, fo) != n) {
                std::printf("[ERR] fwrite failed while creating backup (errno=%d win32=%lu)\n", errno, (unsigned long)GetLastError());
                std::fclose(fi);
                std::fclose(fo);
                cleanup_temp_artifact(tmp);
                return false;
            }
            total += n;
        }
        if (n < kBufSz) {
            if (std::ferror(fi)) {
                std::printf("[ERR] fread failed while creating backup (errno=%d)\n", errno);
                std::fclose(fi);
                std::fclose(fo);
                cleanup_temp_artifact(tmp);
                return false;
            }
            break;
        }
    }
    std::fclose(fi);
    if (std::fflush(fo) != 0) {
        std::fclose(fo);
        cleanup_temp_artifact(tmp);
        return false;
    }
    std::fclose(fo);
    if (total != expectedSz) {
        cleanup_temp_artifact(tmp);
        return false;
    }
    if (!atomic_replace_with_retry(tmp, dst)) {
        cleanup_temp_artifact(tmp);
        return false;
    }
    return true;
}

bool compute_full_sha256(const std::wstring& path, uint8_t outSha[32]) {
    FILE* fi = _wfopen(path.c_str(), L"rb");
    if (!fi) return false;
    Sha256Ctx ctx;
    sha256_init(ctx);
    const size_t kBufSz = 4 * 1024 * 1024;
    std::vector<uint8_t> buf(kBufSz);
    while (true) {
        size_t n = std::fread(buf.data(), 1, kBufSz, fi);
        if (n > 0) sha256_update(ctx, buf.data(), n);
        if (n < kBufSz) {
            if (std::ferror(fi)) { std::fclose(fi); return false; }
            break;
        }
    }
    std::fclose(fi);
    sha256_final(ctx, outSha);
    return true;
}

struct OutWriter {
    FILE* f = nullptr;
    Sha256Ctx sha{};
    uint64_t written = 0;

    bool open(const std::wstring& path) {
        f = _wfopen(path.c_str(), L"wb");
        if (!f) return false;
        sha256_init(sha);
        written = 0;
        return true;
    }
    bool write(const void* data, size_t len) {
        if (len == 0) return true;
        if (std::fwrite(data, 1, len, f) != len) return false;
        sha256_update(sha, data, len);
        written += len;
        return true;
    }
    bool finish(uint8_t outHash[32]) {
        if (!f) return false;
        if (std::fflush(f) != 0) { std::fclose(f); f = nullptr; return false; }
        std::fclose(f);
        f = nullptr;
        sha256_final(sha, outHash);
        return true;
    }
    void abort_and_close(const std::wstring& path) {
        if (f) { std::fclose(f); f = nullptr; }
        cleanup_temp_artifact(path);
    }
};

struct BufReader {
    const uint8_t* p = nullptr;
    size_t len = 0;
    size_t pos = 0;

    bool read_bytes(void* dst, size_t n) {
        if (pos + n > len) return false;
        if (n > 0) std::memcpy(dst, p + pos, n);
        pos += n;
        return true;
    }
    template <typename T>
    bool read_pod(T& out) {
        return read_bytes(&out, sizeof(T));
    }
    bool read_vec(std::vector<uint8_t>& out, size_t n) {
        if (pos + n > len) return false;
        out.resize(n);
        if (n > 0) std::memcpy(out.data(), p + pos, n);
        pos += n;
        return true;
    }
    bool read_u16_str(std::string& out) {
        uint16_t slen = 0;
        if (!read_pod(slen)) return false;
        if (pos + slen > len) return false;
        out.assign(reinterpret_cast<const char*>(p + pos), slen);
        pos += slen;
        return true;
    }
};

bool zlib_inflate_exact(const uint8_t* src, size_t srcLen, std::vector<uint8_t>& dst, size_t rawLen) {
    dst.resize(rawLen);
    if (rawLen == 0) return true;
    if (srcLen > 0xFFFFFFFFull || rawLen > 0xFFFFFFFFull) return false;
    uLongf destLen = static_cast<uLongf>(rawLen);
    int rc = uncompress(dst.data(), &destLen, src, static_cast<uLong>(srcLen));
    return (rc == Z_OK && destLen == static_cast<uLongf>(rawLen));
}

bool zlib_deflate_level9(const uint8_t* src, size_t srcLen, std::vector<uint8_t>& dst) {
    if (srcLen > 0xFFFFFFFFull) return false;
    uLong bound = compressBound(static_cast<uLong>(srcLen));
    dst.resize(bound);
    uLongf destLen = bound;
    int rc = compress2(dst.data(), &destLen, src, static_cast<uLong>(srcLen), 9);
    if (rc != Z_OK) return false;
    dst.resize(destLen);
    return true;
}

inline uint64_t align_up_u64(uint64_t val, uint64_t align) {
    if (align <= 1) return val;
    uint64_t rem = val % align;
    return rem == 0 ? val : (val + (align - rem));
}

inline uint32_t read_u32_le(const uint8_t* p) {
    uint32_t v;
    std::memcpy(&v, p, 4);
    return v;
}

inline void write_u32_le(uint8_t* p, uint32_t v) {
    std::memcpy(p, &v, 4);
}

// ==================== Binary Container & YMTP Headers ====================
#pragma pack(push, 1)
struct Rp6MainHeader {
    char magic[4];
    uint32_t version;
    uint32_t flags;
    uint32_t phys_res_count;
    uint32_t phys_res_type_count;
    uint32_t resource_names_count;
    uint32_t resource_names_block_size;
    uint32_t log_res_count;
    uint32_t sector_alignment;
};

struct Rp6TypeHeader {
    uint32_t bitfields;
    uint32_t data_file_offset;
    uint32_t data_byte_size;
    uint32_t compressed_byte_size;
    uint32_t resource_count;
};

struct Rp6EntryHeader {
    uint32_t bitfields;
    uint32_t data_offset;
    uint32_t data_byte_size;
    int16_t compressed_byte_size;
    int16_t referenced_resource;
};

struct Rp6LogicalHeader {
    uint32_t bitfields;
    uint32_t first_name_index;
    uint32_t first_resource;
};

struct YmtpBundleHeaderV1 {
    char magic[4];          // "YMTP"
    uint16_t version;       // 1 = multi-target bundle
    uint16_t format;        // 0 = bundle
    uint32_t target_count;  // number of embedded container patch specs
    uint8_t body_sha[32];   // SHA-256 of bundle body following this 44-byte header
};

struct YmtpSingleHeaderV2 {
    char magic[4];          // "YMTP"
    uint16_t version;       // 2 = single-container patch
    uint16_t format;        // 1 = RP6L_DYNAMIC, 2 = ABDM_DYNAMIC
    uint8_t spec_sha[32];   // SHA-256 of raw spec body following this 120-byte header
    uint64_t ref_orig_size;
    uint8_t ref_orig_fast_sig[32];
    uint64_t ref_patched_size;
    uint8_t ref_patched_fast_sig[32];
};

struct AnimEventRaw {
    uint16_t fx5;
    uint16_t eid;
    int32_t action_idx;
    uint16_t p3;
    uint16_t pad;
};
#pragma pack(pop)

static_assert(sizeof(Rp6MainHeader) == 36, "Rp6MainHeader size");
static_assert(sizeof(Rp6TypeHeader) == 20, "Rp6TypeHeader size");
static_assert(sizeof(Rp6EntryHeader) == 16, "Rp6EntryHeader size");
static_assert(sizeof(Rp6LogicalHeader) == 12, "Rp6LogicalHeader size");
static_assert(sizeof(YmtpBundleHeaderV1) == 44, "YmtpBundleHeaderV1 size");
static_assert(sizeof(YmtpSingleHeaderV2) == 120, "YmtpSingleHeaderV2 size");
static_assert(sizeof(AnimEventRaw) == 12, "AnimEventRaw size");

constexpr uint8_t kTargetFlagOptional = 0x01u;

enum TargetState : int {
    STATE_ALREADY_PATCHED = 0, // Active container already matches incoming Yamato spec
    STATE_READY_BASE      = 1, // Active container has NO Yamato markers (clean vanilla OR vanilla + HF Blades!)
    STATE_NEEDS_UPGRADE   = 2, // Active container has older/partial Yamato markers -> rollback to .backup-pre-yamato & reapply
    STATE_MISSING         = 10,
    STATE_INCOMPATIBLE    = 20,
};

// ==================== Patch Specification Structures ====================
struct AddedPartSpec {
    uint8_t target_type_id = 0;
    uint8_t entry_mid8 = 0;
    uint32_t raw_len = 0;
    std::vector<uint8_t> z_data;
};

struct AddedLogicalSpec {
    std::string name;
    uint32_t lg_bitfields = 0;
    std::vector<AddedPartSpec> parts;
};

struct AnimActionRefSpec {
    int32_t preferred_orig_idx = -1;
    std::vector<uint8_t> bytes;
};

struct AddedAnimTrackSpec {
    std::string name;
    uint8_t rec_raw[56]{};
    std::vector<AnimEventRaw> events;
    std::string anm_name;
};

struct AnimMergeSpec {
    std::string logical_name;
    std::vector<AnimActionRefSpec> action_refs;
    std::vector<AddedAnimTrackSpec> added_tracks;
};

struct Rp6PatchSpec {
    bool has_fx = false;
    std::string fx_sentinel;
    std::vector<uint8_t> fx_append_raw;
    std::unordered_set<std::string> fx_added_names;

    std::vector<AnimMergeSpec> anim_merges;
    std::vector<AddedLogicalSpec> added_logicals;
};

struct AbdmOpSpec {
    uint8_t op_code = 0; // 1 = string (with trailing NUL), 2 = material blob
    uint32_t hash = 0;
    std::vector<uint8_t> payload;
};

struct AbdmPatchSpec {
    std::vector<AbdmOpSpec> ops;
};

struct ContainerPatchEntry {
    std::string rel_path_norm;
    std::wstring rel_path_w;
    uint8_t format = 0; // 1 = RP6L, 2 = ABDM
    uint8_t flags = 0;  // kTargetFlagOptional
    std::vector<uint8_t> raw_spec_body;
    Rp6PatchSpec rp6;
    AbdmPatchSpec abdm;
};

bool extract_fx_record_names(const std::vector<uint8_t>& blob, std::unordered_set<std::string>& outNames) {
    size_t pos = 0;
    size_t n = blob.size();
    while (pos < n) {
        if (blob[pos] == 0) return false; // append_raw must contain complete non-empty FX records without trailer
        const void* nul1p = std::memchr(blob.data() + pos, 0, n - pos);
        if (!nul1p) return false;
        size_t nul1 = size_t(static_cast<const uint8_t*>(nul1p) - blob.data());
        outNames.emplace(reinterpret_cast<const char*>(blob.data() + pos), nul1 - pos);
        size_t bodyStart = nul1 + 2; // skip NUL + 1-byte tag
        if (bodyStart >= n) return false;
        const void* nul2p = std::memchr(blob.data() + bodyStart, 0, n - bodyStart);
        if (!nul2p) return false;
        size_t nul2 = size_t(static_cast<const uint8_t*>(nul2p) - blob.data());
        pos = nul2 + 1;
    }
    return !outNames.empty();
}

bool parse_rp6_patch_spec(BufReader& br, Rp6PatchSpec& out) {
    uint8_t hasFx = 0;
    if (!br.read_pod(hasFx)) return false;
    out.has_fx = (hasFx != 0);
    if (out.has_fx) {
        uint32_t rawLen = 0, zLen = 0;
        std::vector<uint8_t> zBuf;
        if (!br.read_u16_str(out.fx_sentinel)) return false;
        if (!br.read_pod(rawLen) || !br.read_pod(zLen)) return false;
        if (!br.read_vec(zBuf, zLen)) return false;
        if (!zlib_inflate_exact(zBuf.data(), zBuf.size(), out.fx_append_raw, rawLen)) return false;
        if (!extract_fx_record_names(out.fx_append_raw, out.fx_added_names)) return false;
    }

    uint8_t hasAnim = 0;
    if (!br.read_pod(hasAnim)) return false;
    if (hasAnim != 0) {
        uint32_t rawLen = 0, zLen = 0;
        std::vector<uint8_t> zBuf, rawBuf;
        if (!br.read_pod(rawLen) || !br.read_pod(zLen)) return false;
        if (!br.read_vec(zBuf, zLen)) return false;
        if (!zlib_inflate_exact(zBuf.data(), zBuf.size(), rawBuf, rawLen)) return false;

        BufReader abr{rawBuf.data(), rawBuf.size(), 0};
        uint32_t mergeCount = 0;
        if (!abr.read_pod(mergeCount)) return false;
        out.anim_merges.resize(mergeCount);
        for (uint32_t m = 0; m < mergeCount; ++m) {
            AnimMergeSpec& ms = out.anim_merges[m];
            if (!abr.read_u16_str(ms.logical_name)) return false;
            uint32_t actCnt = 0;
            if (!abr.read_pod(actCnt)) return false;
            ms.action_refs.resize(actCnt);
            for (uint32_t a = 0; a < actCnt; ++a) {
                uint32_t blen = 0;
                if (!abr.read_pod(ms.action_refs[a].preferred_orig_idx)) return false;
                if (!abr.read_pod(blen)) return false;
                if (!abr.read_vec(ms.action_refs[a].bytes, blen)) return false;
            }
            uint32_t trkCnt = 0;
            if (!abr.read_pod(trkCnt)) return false;
            ms.added_tracks.resize(trkCnt);
            for (uint32_t t = 0; t < trkCnt; ++t) {
                AddedAnimTrackSpec& ts = ms.added_tracks[t];
                if (!abr.read_u16_str(ts.name)) return false;
                if (!abr.read_bytes(ts.rec_raw, 56)) return false;
                uint32_t evCnt = 0;
                if (!abr.read_pod(evCnt)) return false;
                ts.events.resize(evCnt);
                if (evCnt > 0 && !abr.read_bytes(ts.events.data(), size_t(evCnt) * sizeof(AnimEventRaw))) return false;
                for (const auto& ev : ts.events) {
                    if (ev.action_idx >= 0 && uint32_t(ev.action_idx) >= actCnt) return false;
                }
                if (!abr.read_u16_str(ts.anm_name)) return false;
            }
        }
        if (abr.pos != abr.len) return false;
    }

    uint32_t addCnt = 0;
    if (!br.read_pod(addCnt)) return false;
    out.added_logicals.resize(addCnt);
    for (uint32_t i = 0; i < addCnt; ++i) {
        AddedLogicalSpec& ls = out.added_logicals[i];
        uint32_t pCnt = 0;
        if (!br.read_u16_str(ls.name)) return false;
        if (!br.read_pod(ls.lg_bitfields) || !br.read_pod(pCnt)) return false;
        ls.parts.resize(pCnt);
        for (uint32_t p = 0; p < pCnt; ++p) {
            uint32_t zLen = 0;
            if (!br.read_pod(ls.parts[p].target_type_id)) return false;
            if (!br.read_pod(ls.parts[p].entry_mid8)) return false;
            if (!br.read_pod(ls.parts[p].raw_len) || !br.read_pod(zLen)) return false;
            if (!br.read_vec(ls.parts[p].z_data, zLen)) return false;
        }
    }
    return br.pos == br.len;
}

bool parse_abdm_patch_spec(BufReader& br, AbdmPatchSpec& out) {
    uint32_t rawLen = 0, zLen = 0;
    std::vector<uint8_t> zBuf, rawBuf;
    if (!br.read_pod(rawLen) || !br.read_pod(zLen)) return false;
    if (!br.read_vec(zBuf, zLen)) return false;
    if (br.pos != br.len) return false;
    if (!zlib_inflate_exact(zBuf.data(), zBuf.size(), rawBuf, rawLen)) return false;

    BufReader obr{rawBuf.data(), rawBuf.size(), 0};
    uint32_t opCnt = 0;
    if (!obr.read_pod(opCnt)) return false;
    out.ops.resize(opCnt);
    for (uint32_t i = 0; i < opCnt; ++i) {
        uint32_t plen = 0;
        if (!obr.read_pod(out.ops[i].op_code) || !obr.read_pod(out.ops[i].hash) || !obr.read_pod(plen)) return false;
        if (out.ops[i].op_code != 1 && out.ops[i].op_code != 2) return false;
        if (!obr.read_vec(out.ops[i].payload, plen)) return false;
        if (out.ops[i].op_code == 1) {
            if (plen == 0 || out.ops[i].payload.back() != 0) return false;
            uint32_t expectedHash = abdm_hash_bytes(out.ops[i].payload.data(), plen - 1);
            if (expectedHash != out.ops[i].hash) return false;
        }
    }
    return obr.pos == obr.len;
}

int load_single_ymtp(const std::wstring& patchPath, ContainerPatchEntry& outEntry) {
    if (!file_exists_w(patchPath)) {
        std::printf("[ERR] Patch file not found.\n");
        return 2;
    }
    uint64_t patchSz = 0;
    if (!get_file_size_w(patchPath, patchSz) || patchSz <= sizeof(YmtpSingleHeaderV2)) {
        std::printf("[ERR] Invalid single YMTP patch file.\n");
        return 2;
    }
    std::vector<uint8_t> patchBytes(static_cast<size_t>(patchSz));
    FILE* fp = _wfopen(patchPath.c_str(), L"rb");
    if (!fp) return 2;
    if (std::fread(patchBytes.data(), 1, patchBytes.size(), fp) != patchBytes.size()) {
        std::fclose(fp);
        return 2;
    }
    std::fclose(fp);

    YmtpSingleHeaderV2 hdr{};
    std::memcpy(&hdr, patchBytes.data(), sizeof(hdr));
    if (std::memcmp(hdr.magic, "YMTP", 4) != 0 || hdr.version != 2 || (hdr.format != 1 && hdr.format != 2)) {
        std::printf("[ERR] Unsupported single patch format (expected YMTP v2).\n");
        return 2;
    }
    const uint8_t* bodyPtr = patchBytes.data() + sizeof(YmtpSingleHeaderV2);
    size_t bodyLen = patchBytes.size() - sizeof(YmtpSingleHeaderV2);
    uint8_t calcSha[32];
    sha256_buffer(bodyPtr, bodyLen, calcSha);
    if (std::memcmp(calcSha, hdr.spec_sha, 32) != 0) {
        std::printf("[ERR] Corrupted YMTP patch file (SHA-256 mismatch).\n");
        return 2;
    }

    outEntry.format = static_cast<uint8_t>(hdr.format);
    outEntry.flags = 0;
    outEntry.raw_spec_body.assign(bodyPtr, bodyPtr + bodyLen);
    BufReader br{outEntry.raw_spec_body.data(), outEntry.raw_spec_body.size(), 0};
    bool ok = (outEntry.format == 1) ? parse_rp6_patch_spec(br, outEntry.rp6) : parse_abdm_patch_spec(br, outEntry.abdm);
    if (!ok) {
        std::printf("[ERR] Malformed YMTP specification payload.\n");
        return 2;
    }
    return 0;
}

int load_ymtp_bundle(const std::wstring& bundlePath, std::vector<ContainerPatchEntry>& outEntries) {
    if (!file_exists_w(bundlePath)) {
        std::printf("[ERR] Bundle file not found: %s\n", wide_to_utf8(bundlePath).c_str());
        return 2;
    }
    uint64_t sz = 0;
    if (!get_file_size_w(bundlePath, sz) || sz <= sizeof(YmtpBundleHeaderV1)) {
        std::printf("[ERR] Invalid YMTP bundle file.\n");
        return 2;
    }
    std::vector<uint8_t> raw(static_cast<size_t>(sz));
    FILE* fp = _wfopen(bundlePath.c_str(), L"rb");
    if (!fp) return 2;
    if (std::fread(raw.data(), 1, raw.size(), fp) != raw.size()) {
        std::fclose(fp);
        return 2;
    }
    std::fclose(fp);

    YmtpBundleHeaderV1 hdr{};
    std::memcpy(&hdr, raw.data(), sizeof(hdr));
    if (std::memcmp(hdr.magic, "YMTP", 4) != 0 || hdr.version != 1 || hdr.format != 0 || hdr.target_count == 0 || hdr.target_count > 64) {
        std::printf("[ERR] Unsupported bundle header (expected YMTP bundle v1).\n");
        return 2;
    }

    const uint8_t* bodyPtr = raw.data() + sizeof(YmtpBundleHeaderV1);
    size_t bodyLen = raw.size() - sizeof(YmtpBundleHeaderV1);
    uint8_t calcSha[32];
    sha256_buffer(bodyPtr, bodyLen, calcSha);
    if (std::memcmp(calcSha, hdr.body_sha, 32) != 0) {
        std::printf("[ERR] Corrupted YMTP bundle (SHA-256 mismatch).\n");
        return 2;
    }

    BufReader br{bodyPtr, bodyLen, 0};
    outEntries.clear();
    outEntries.resize(hdr.target_count);
    for (uint32_t i = 0; i < hdr.target_count; ++i) {
        ContainerPatchEntry& ce = outEntries[i];
        std::string rawRel;
        uint32_t specLen = 0;
        if (!br.read_u16_str(rawRel)) return 2;
        if (!normalize_safe_rel_path(rawRel, ce.rel_path_w, ce.rel_path_norm)) {
            std::printf("[ERR] Unsafe relative target path in bundle: %s\n", rawRel.c_str());
            return 2;
        }
        if (!br.read_pod(ce.format) || !br.read_pod(ce.flags) || !br.read_pod(specLen)) return 2;
        if (ce.format != 1 && ce.format != 2) return 2;
        if (!br.read_vec(ce.raw_spec_body, specLen)) return 2;

        BufReader sbr{ce.raw_spec_body.data(), ce.raw_spec_body.size(), 0};
        bool ok = (ce.format == 1) ? parse_rp6_patch_spec(sbr, ce.rp6) : parse_abdm_patch_spec(sbr, ce.abdm);
        if (!ok) {
            std::printf("[ERR] Malformed container spec for %s\n", ce.rel_path_norm.c_str());
            return 2;
        }
    }
    if (br.pos != br.len) {
        std::printf("[ERR] Trailing bytes in YMTP bundle.\n");
        return 2;
    }
    return 0;
}

// ==================== RP6L Dynamic Reader, Checker & Merger ====================
struct Rp6ArchiveHeaders {
    Rp6MainHeader main{};
    std::vector<Rp6TypeHeader> types;
    std::vector<Rp6EntryHeader> entries;
    std::vector<Rp6LogicalHeader> logicals;
    std::vector<uint32_t> names_indices;
    std::vector<uint8_t> names_block;
    std::unordered_map<std::string, uint32_t> name_to_logical;

    std::string logical_name(uint32_t li) const {
        if (li >= names_indices.size()) return std::string();
        uint32_t off = names_indices[li];
        if (off >= names_block.size()) return std::string();
        const uint8_t* start = names_block.data() + off;
        const void* nul = std::memchr(start, 0, names_block.size() - off);
        size_t len = nul ? size_t(static_cast<const uint8_t*>(nul) - start) : (names_block.size() - off);
        return std::string(reinterpret_cast<const char*>(start), len);
    }

    int find_section_by_type_id(uint8_t tid) const {
        for (size_t i = 0; i < types.size(); ++i) {
            if ((types[i].bitfields & 0xFFu) == tid) return static_cast<int>(i);
        }
        return -1;
    }

    uint64_t header_byte_size() const {
        return uint64_t(sizeof(Rp6MainHeader))
             + uint64_t(types.size()) * sizeof(Rp6TypeHeader)
             + uint64_t(entries.size()) * sizeof(Rp6EntryHeader)
             + uint64_t(logicals.size()) * sizeof(Rp6LogicalHeader)
             + uint64_t(names_indices.size()) * sizeof(uint32_t)
             + uint64_t(names_block.size());
    }
};

bool read_rp6_headers(FILE* f, uint64_t fileSz, Rp6ArchiveHeaders& rp) {
    if (fileSz < sizeof(Rp6MainHeader)) return false;
    if (_fseeki64(f, 0, SEEK_SET) != 0) return false;
    if (std::fread(&rp.main, sizeof(rp.main), 1, f) != 1) return false;
    if (std::memcmp(rp.main.magic, "RP6L", 4) != 0 || rp.main.version != 1) return false;

    uint32_t tCnt = rp.main.phys_res_type_count;
    uint32_t eCnt = rp.main.phys_res_count;
    uint32_t nCnt = rp.main.resource_names_count;
    uint32_t nBlk = rp.main.resource_names_block_size;
    if (tCnt > 256 || eCnt > 2000000 || nCnt > 1000000 || nBlk > (64u << 20)) return false;

    uint64_t hdrTotal = uint64_t(sizeof(Rp6MainHeader)) + uint64_t(tCnt) * 20 + uint64_t(eCnt) * 16 +
                        uint64_t(nCnt) * 12 + uint64_t(nCnt) * 4 + uint64_t(nBlk);
    if (hdrTotal > fileSz) return false;

    rp.types.resize(tCnt);
    rp.entries.resize(eCnt);
    rp.logicals.resize(nCnt);
    rp.names_indices.resize(nCnt);
    rp.names_block.resize(nBlk);

    if (tCnt > 0 && std::fread(rp.types.data(), sizeof(Rp6TypeHeader), tCnt, f) != tCnt) return false;
    if (eCnt > 0 && std::fread(rp.entries.data(), sizeof(Rp6EntryHeader), eCnt, f) != eCnt) return false;
    if (nCnt > 0 && std::fread(rp.logicals.data(), sizeof(Rp6LogicalHeader), nCnt, f) != nCnt) return false;
    if (nCnt > 0 && std::fread(rp.names_indices.data(), sizeof(uint32_t), nCnt, f) != nCnt) return false;
    if (nBlk > 0 && std::fread(rp.names_block.data(), 1, nBlk, f) != nBlk) return false;

    rp.name_to_logical.clear();
    rp.name_to_logical.reserve(nCnt);
    for (uint32_t i = 0; i < nCnt; ++i) {
        rp.name_to_logical[rp.logical_name(i)] = i;
    }
    return true;
}

bool read_rp6_section_payload(FILE* f, const Rp6TypeHeader& th, std::vector<uint8_t>& outPayload) {
    if (_fseeki64(f, int64_t(uint64_t(th.data_file_offset)), SEEK_SET) != 0) return false;
    if (th.compressed_byte_size > 0) {
        std::vector<uint8_t> comp(th.compressed_byte_size);
        if (std::fread(comp.data(), 1, comp.size(), f) != comp.size()) return false;
        return zlib_inflate_exact(comp.data(), comp.size(), outPayload, th.data_byte_size);
    } else {
        outPayload.resize(th.data_byte_size);
        if (th.data_byte_size > 0 && std::fread(outPayload.data(), 1, th.data_byte_size, f) != th.data_byte_size) return false;
        return true;
    }
}

bool read_rp6_part_cached(FILE* f, const Rp6ArchiveHeaders& rp, uint32_t ei,
                          std::unordered_map<uint32_t, std::vector<uint8_t>>& secCache,
                          std::vector<uint8_t>& outPart) {
    if (ei >= rp.entries.size()) return false;
    const Rp6EntryHeader& e = rp.entries[ei];
    uint32_t si = e.bitfields & 0xFFu;
    if (si >= rp.types.size()) return false;
    const Rp6TypeHeader& th = rp.types[si];
    if (uint64_t(e.data_offset) + uint64_t(e.data_byte_size) > uint64_t(th.data_byte_size)) return false;

    if (th.compressed_byte_size == 0) {
        outPart.resize(e.data_byte_size);
        if (_fseeki64(f, int64_t(uint64_t(th.data_file_offset) + uint64_t(e.data_offset)), SEEK_SET) != 0) return false;
        if (e.data_byte_size > 0 && std::fread(outPart.data(), 1, e.data_byte_size, f) != e.data_byte_size) return false;
        return true;
    }
    auto it = secCache.find(si);
    if (it == secCache.end()) {
        std::vector<uint8_t> payload;
        if (!read_rp6_section_payload(f, th, payload)) return false;
        it = secCache.emplace(si, std::move(payload)).first;
    }
    const std::vector<uint8_t>& sec = it->second;
    outPart.assign(sec.begin() + e.data_offset, sec.begin() + e.data_offset + e.data_byte_size);
    return true;
}

// ==================== FX (0x50) Coexistence-Safe Scanner ====================
bool find_fx_entry_index(const Rp6ArchiveHeaders& rp, uint32_t& outEi) {
    int64_t fxLi = -1;
    auto it = rp.name_to_logical.find("FX");
    if (it != rp.name_to_logical.end()) {
        fxLi = it->second;
    } else {
        for (size_t i = 0; i < rp.logicals.size(); ++i) {
            if (((rp.logicals[i].bitfields >> 16) & 0xFFu) == 0x50u) {
                fxLi = static_cast<int64_t>(i);
                break;
            }
        }
    }
    if (fxLi < 0) return false;
    const Rp6LogicalHeader& lh = rp.logicals[static_cast<size_t>(fxLi)];
    if (((lh.bitfields >> 16) & 0xFFu) != 0x50u) return false;
    if ((lh.bitfields & 0xFFu) != 1u) return false;
    if (lh.first_resource >= rp.entries.size()) return false;
    outEi = lh.first_resource;
    return true;
}

// Scans FX (0x50) table while IGNORING MGRR HF Blades ("mgr_hf_*") or other foreign mod FX records!
// Only flags Yamato's own sentinel / spec FX names / Yamato-prefixed FX names.
bool scan_fx_blob_yamato(const std::vector<uint8_t>& data,
                         const std::string& sentinel,
                         const std::unordered_set<std::string>& specFxNames,
                         size_t& outTrailerPos,
                         bool& outHasSentinel,
                         size_t& outYamatoRecordCount) {
    size_t pos = 0;
    size_t n = data.size();
    outHasSentinel = false;
    outYamatoRecordCount = 0;
    while (pos < n) {
        if (data[pos] == 0) break;
        const void* nul1p = std::memchr(data.data() + pos, 0, n - pos);
        if (!nul1p) return false;
        size_t nul1 = size_t(static_cast<const uint8_t*>(nul1p) - data.data());
        std::string recName(reinterpret_cast<const char*>(data.data() + pos), nul1 - pos);
        if (!sentinel.empty() && recName == sentinel) {
            outHasSentinel = true;
        }
        if (specFxNames.count(recName) > 0 || is_yamato_identifier(recName)) {
            ++outYamatoRecordCount;
        }
        size_t bodyStart = nul1 + 2;
        if (bodyStart >= n) return false;
        const void* nul2p = std::memchr(data.data() + bodyStart, 0, n - bodyStart);
        if (!nul2p) return false;
        size_t nul2 = size_t(static_cast<const uint8_t*>(nul2p) - data.data());
        pos = nul2 + 1;
    }
    outTrailerPos = pos;
    return true;
}

// ==================== AnimScript (0x42 / 0x43) Parser & Serializer ====================
struct ParsedAnimTrack {
    std::string name;
    uint8_t rec_raw[56]{};
    std::vector<AnimEventRaw> events;
    std::string anm_name;
};

struct ParsedAnimScript {
    std::vector<ParsedAnimTrack> tracks;
    std::vector<std::vector<uint8_t>> actions;
};

bool parse_compiled_animscript(const std::vector<uint8_t>& d0, const std::vector<uint8_t>& d1, ParsedAnimScript& out) {
    if (d1.size() < 8) return false;
    uint32_t numTracks = read_u32_le(d1.data());
    uint32_t numActions = read_u32_le(d1.data() + 4);
    size_t pos = 8;
    out.actions.clear();
    out.actions.reserve(numActions);

    for (uint32_t ai = 0; ai < numActions; ++ai) {
        size_t start = pos;
        if (pos + 4 > d1.size()) return false;
        uint32_t ncalls = read_u32_le(d1.data() + pos);
        pos += 4;
        for (uint32_t c = 0; c < ncalls; ++c) {
            const void* fnEnd = std::memchr(d1.data() + pos, 0, d1.size() - pos);
            if (!fnEnd) return false;
            pos = size_t(static_cast<const uint8_t*>(fnEnd) - d1.data()) + 1;
            if (pos + 4 > d1.size()) return false;
            uint32_t nargs = read_u32_le(d1.data() + pos);
            pos += 4;
            for (uint32_t a = 0; a < nargs; ++a) {
                if (pos >= d1.size()) return false;
                uint8_t tag = d1[pos++];
                if (tag == 'i' || tag == 'f') {
                    if (pos + 4 > d1.size()) return false;
                    pos += 4;
                } else if (tag == 's') {
                    const void* sEnd = std::memchr(d1.data() + pos, 0, d1.size() - pos);
                    if (!sEnd) return false;
                    pos = size_t(static_cast<const uint8_t*>(sEnd) - d1.data()) + 1;
                } else if (tag == 'v') {
                    if (pos + 12 > d1.size()) return false;
                    pos += 12;
                } else if (tag == 'b') {
                    if (pos + 1 > d1.size()) return false;
                    pos += 1;
                } else {
                    return false;
                }
            }
        }
        out.actions.emplace_back(d1.begin() + start, d1.begin() + pos);
    }

    std::vector<std::string> anmNames(numTracks);
    for (uint32_t i = 0; i < numTracks; ++i) {
        const void* aEnd = std::memchr(d1.data() + pos, 0, d1.size() - pos);
        if (!aEnd) return false;
        size_t endIdx = size_t(static_cast<const uint8_t*>(aEnd) - d1.data());
        anmNames[i].assign(reinterpret_cast<const char*>(d1.data() + pos), endIdx - pos);
        pos = endIdx + 1;
    }
    if (pos != d1.size()) return false;

    size_t tEnd = size_t(numTracks) * 56;
    if (tEnd > d0.size()) return false;
    uint64_t totalEvents = 0;
    for (uint32_t i = 0; i < numTracks; ++i) {
        totalEvents += read_u32_le(d0.data() + size_t(i) * 56 + 48);
    }
    uint64_t evEnd64 = uint64_t(tEnd) + totalEvents * 12;
    if (evEnd64 > d0.size()) return false;
    size_t evEnd = static_cast<size_t>(evEnd64);
    const uint8_t* strTab = d0.data() + evEnd;
    size_t strTabLen = d0.size() - evEnd;

    out.tracks.clear();
    out.tracks.resize(numTracks);
    size_t evCursor = 0;
    for (uint32_t i = 0; i < numTracks; ++i) {
        ParsedAnimTrack& trk = out.tracks[i];
        std::memcpy(trk.rec_raw, d0.data() + size_t(i) * 56, 56);
        uint32_t sOff = read_u32_le(trk.rec_raw);
        if (sOff >= strTabLen) return false;
        const void* sEnd = std::memchr(strTab + sOff, 0, strTabLen - sOff);
        if (!sEnd) return false;
        size_t sLen = size_t(static_cast<const uint8_t*>(sEnd) - (strTab + sOff));
        trk.name.assign(reinterpret_cast<const char*>(strTab + sOff), sLen);

        uint32_t nEv = read_u32_le(trk.rec_raw + 48);
        trk.events.resize(nEv);
        if (nEv > 0) {
            std::memcpy(trk.events.data(), d0.data() + tEnd + evCursor * 12, size_t(nEv) * 12);
        }
        evCursor += nEv;
        trk.anm_name = std::move(anmNames[i]);
    }
    return true;
}

void serialize_compiled_animscript(ParsedAnimScript& script, std::vector<uint8_t>& outD0, std::vector<uint8_t>& outD1) {
    std::sort(script.tracks.begin(), script.tracks.end(),
              [](const ParsedAnimTrack& a, const ParsedAnimTrack& b) { return a.name < b.name; });

    size_t nTracks = script.tracks.size();
    size_t totalEvs = 0;
    size_t strBytes = 0;
    size_t anmBytes = 0;
    for (const auto& t : script.tracks) {
        totalEvs += t.events.size();
        strBytes += t.name.size() + 1;
        anmBytes += t.anm_name.size() + 1;
    }

    outD0.clear();
    outD0.resize(nTracks * 56 + totalEvs * 12 + strBytes);
    uint8_t* pRec = outD0.data();
    uint8_t* pEv  = outD0.data() + nTracks * 56;
    uint8_t* pStr = outD0.data() + nTracks * 56 + totalEvs * 12;

    uint32_t curStrOff = 0;
    for (auto& t : script.tracks) {
        write_u32_le(t.rec_raw, curStrOff);
        write_u32_le(t.rec_raw + 48, static_cast<uint32_t>(t.events.size()));
        std::memcpy(pRec, t.rec_raw, 56);
        pRec += 56;
        if (!t.events.empty()) {
            size_t eb = t.events.size() * 12;
            std::memcpy(pEv, t.events.data(), eb);
            pEv += eb;
        }
        std::memcpy(pStr, t.name.data(), t.name.size());
        pStr[t.name.size()] = 0;
        pStr += t.name.size() + 1;
        curStrOff += static_cast<uint32_t>(t.name.size() + 1);
    }

    size_t actBlobBytes = 0;
    for (const auto& ab : script.actions) actBlobBytes += ab.size();
    outD1.clear();
    outD1.resize(8 + actBlobBytes + anmBytes);
    write_u32_le(outD1.data(), static_cast<uint32_t>(nTracks));
    write_u32_le(outD1.data() + 4, static_cast<uint32_t>(script.actions.size()));
    uint8_t* pAct = outD1.data() + 8;
    for (const auto& ab : script.actions) {
        if (!ab.empty()) {
            std::memcpy(pAct, ab.data(), ab.size());
            pAct += ab.size();
        }
    }
    for (const auto& t : script.tracks) {
        std::memcpy(pAct, t.anm_name.data(), t.anm_name.size());
        pAct[t.anm_name.size()] = 0;
        pAct += t.anm_name.size() + 1;
    }
}

// ==================== RP6L Coexistence State Inspection & Dynamic Rewrite ====================
TargetState inspect_rp6_state(const std::wstring& targetPath, const Rp6PatchSpec& spec) {
    if (!file_exists_w(targetPath)) return STATE_MISSING;
    uint64_t fileSz = 0;
    if (!get_file_size_w(targetPath, fileSz)) return STATE_INCOMPATIBLE;

    FILE* f = _wfopen(targetPath.c_str(), L"rb");
    if (!f) return STATE_INCOMPATIBLE;

    Rp6ArchiveHeaders rp;
    if (!read_rp6_headers(f, fileSz, rp)) {
        std::fclose(f);
        return STATE_INCOMPATIBLE;
    }

    bool anyClean = false;
    bool anyPatched = false;
    bool anyUpgrade = false;
    std::unordered_map<uint32_t, std::vector<uint8_t>> secCache;

    // 1. Check added logicals (ignoring MGR_HF_* and other foreign logicals!)
    if (!spec.added_logicals.empty()) {
        std::unordered_set<std::string> specLogicalNames;
        for (const auto& add : spec.added_logicals) specLogicalNames.insert(add.name);

        size_t extraYamatoLogicals = 0;
        for (const auto& kv : rp.name_to_logical) {
            if (is_yamato_identifier(kv.first) && !specLogicalNames.count(kv.first)) {
                ++extraYamatoLogicals;
            }
        }

        size_t presentCnt = 0;
        bool allMatch = (extraYamatoLogicals == 0);
        for (const auto& add : spec.added_logicals) {
            for (const auto& ps : add.parts) {
                if (rp.find_section_by_type_id(ps.target_type_id) < 0) {
                    std::fclose(f);
                    return STATE_INCOMPATIBLE;
                }
            }
            auto it = rp.name_to_logical.find(add.name);
            if (it != rp.name_to_logical.end()) {
                ++presentCnt;
                const Rp6LogicalHeader& lh = rp.logicals[it->second];
                uint32_t pCnt = lh.bitfields & 0xFFu;
                if (lh.bitfields != add.lg_bitfields || pCnt != add.parts.size() ||
                    uint64_t(lh.first_resource) + pCnt > rp.entries.size()) {
                    allMatch = false;
                } else {
                    for (uint32_t p = 0; p < pCnt; ++p) {
                        uint32_t ei = lh.first_resource + p;
                        const Rp6EntryHeader& e = rp.entries[ei];
                        uint32_t si = e.bitfields & 0xFFu;
                        uint8_t mid8 = static_cast<uint8_t>((e.bitfields >> 8) & 0xFFu);
                        if (si >= rp.types.size() ||
                            (rp.types[si].bitfields & 0xFFu) != add.parts[p].target_type_id ||
                            mid8 != add.parts[p].entry_mid8 ||
                            e.data_byte_size != add.parts[p].raw_len ||
                            (add.parts[p].target_type_id == 0xF0u && (e.data_offset % 160u) != 0u)) {
                            allMatch = false;
                            break;
                        }
                        std::vector<uint8_t> curPart, expPart;
                        if (!read_rp6_part_cached(f, rp, ei, secCache, curPart) ||
                            !zlib_inflate_exact(add.parts[p].z_data.data(), add.parts[p].z_data.size(), expPart, add.parts[p].raw_len) ||
                            curPart != expPart) {
                            allMatch = false;
                            break;
                        }
                    }
                }
            }
        }
        if (presentCnt == 0 && extraYamatoLogicals == 0) anyClean = true;
        else if (presentCnt == spec.added_logicals.size() && allMatch) anyPatched = true;
        else anyUpgrade = true;
    }

    // 2. Check FX merge (preserving mgr_hf_* FX records untouched!)
    if (spec.has_fx) {
        uint32_t fxEi = 0;
        std::vector<uint8_t> fxBytes;
        size_t trailerPos = 0;
        bool hasSentinel = false;
        size_t yamatoFxCnt = 0;
        if (!find_fx_entry_index(rp, fxEi) ||
            !read_rp6_part_cached(f, rp, fxEi, secCache, fxBytes) ||
            !scan_fx_blob_yamato(fxBytes, spec.fx_sentinel, spec.fx_added_names, trailerPos, hasSentinel, yamatoFxCnt)) {
            std::fclose(f);
            return STATE_INCOMPATIBLE;
        }
        if (yamatoFxCnt == 0 && !hasSentinel) {
            anyClean = true;
        } else if (hasSentinel && yamatoFxCnt == spec.fx_added_names.size() &&
                   trailerPos >= spec.fx_append_raw.size() &&
                   std::memcmp(fxBytes.data() + trailerPos - spec.fx_append_raw.size(),
                               spec.fx_append_raw.data(), spec.fx_append_raw.size()) == 0) {
            anyPatched = true;
        } else {
            anyUpgrade = true;
        }
    }

    // 3. Check AnimScript merges (preserving _mgrblade_ / _mgrmura_ tracks & actions untouched!)
    for (const auto& am : spec.anim_merges) {
        auto it = rp.name_to_logical.find(am.logical_name);
        if (it == rp.name_to_logical.end()) {
            std::fclose(f);
            return STATE_INCOMPATIBLE;
        }
        const Rp6LogicalHeader& lh = rp.logicals[it->second];
        if ((lh.bitfields & 0xFFu) != 2u || uint64_t(lh.first_resource) + 2 > rp.entries.size()) {
            std::fclose(f);
            return STATE_INCOMPATIBLE;
        }
        std::vector<uint8_t> d0, d1;
        ParsedAnimScript parsed;
        if (!read_rp6_part_cached(f, rp, lh.first_resource, secCache, d0) ||
            !read_rp6_part_cached(f, rp, lh.first_resource + 1, secCache, d1) ||
            !parse_compiled_animscript(d0, d1, parsed)) {
            std::fclose(f);
            return STATE_INCOMPATIBLE;
        }
        std::unordered_set<std::string> specTrackNames;
        for (const auto& at : am.added_tracks) specTrackNames.insert(at.name);

        std::unordered_map<std::string, size_t> trkMap;
        size_t yamatoTrackCount = 0;
        for (size_t i = 0; i < parsed.tracks.size(); ++i) {
            const std::string& tn = parsed.tracks[i].name;
            trkMap[tn] = i;
            if (specTrackNames.count(tn) > 0 || is_yamato_identifier(tn)) {
                ++yamatoTrackCount;
            }
        }
        if (yamatoTrackCount == 0) {
            anyClean = true;
        } else if (yamatoTrackCount == am.added_tracks.size()) {
            bool ok = true;
            for (const auto& at : am.added_tracks) {
                auto tit = trkMap.find(at.name);
                if (tit == trkMap.end()) { ok = false; break; }
                const ParsedAnimTrack& got = parsed.tracks[tit->second];
                if (std::memcmp(got.rec_raw + 4, at.rec_raw + 4, 52) != 0 ||
                    got.anm_name != at.anm_name ||
                    got.events.size() != at.events.size()) {
                    ok = false;
                    break;
                }
                for (size_t j = 0; j < at.events.size(); ++j) {
                    const AnimEventRaw& expEv = at.events[j];
                    const AnimEventRaw& gotEv = got.events[j];
                    if (expEv.fx5 != gotEv.fx5 || expEv.eid != gotEv.eid || expEv.p3 != gotEv.p3 || expEv.pad != gotEv.pad) {
                        ok = false;
                        break;
                    }
                    if (expEv.action_idx < 0) {
                        if (gotEv.action_idx != expEv.action_idx) { ok = false; break; }
                    } else {
                        if (gotEv.action_idx < 0 || size_t(gotEv.action_idx) >= parsed.actions.size() ||
                            parsed.actions[size_t(gotEv.action_idx)] != am.action_refs[size_t(expEv.action_idx)].bytes) {
                            ok = false;
                            break;
                        }
                    }
                }
                if (!ok) break;
            }
            if (ok) anyPatched = true;
            else anyUpgrade = true;
        } else {
            anyUpgrade = true;
        }
    }

    std::fclose(f);
    if (anyUpgrade || (anyClean && anyPatched)) return STATE_NEEDS_UPGRADE;
    if (anyPatched && !anyClean) return STATE_ALREADY_PATCHED;
    if (anyClean && !anyPatched) return STATE_READY_BASE;
    return STATE_INCOMPATIBLE;
}

struct SectionBlockLayout {
    bool is_appended = false;
    uint32_t orig_offset = 0;
    uint32_t orig_size = 0;
    uint32_t new_offset = 0;
    const std::vector<uint8_t>* replacement = nullptr;

    uint32_t effective_size() const {
        return replacement ? static_cast<uint32_t>(replacement->size()) : orig_size;
    }
};

uint32_t infer_section_align(const std::vector<SectionBlockLayout>& sortedOrigBlocks) {
    static const uint32_t kCands[4] = {32, 16, 8, 4};
    for (uint32_t cand : kCands) {
        uint64_t cur = 0;
        bool ok = true;
        for (const auto& blk : sortedOrigBlocks) {
            if (uint64_t(blk.orig_offset) != align_up_u64(cur, cand)) {
                ok = false;
                break;
            }
            cur = uint64_t(blk.orig_offset) + uint64_t(blk.orig_size);
        }
        if (ok) return cand;
    }
    return 4;
}

struct PreparedRp6Section {
    enum Mode { COPY_RAW, STREAM_APPEND_UNCOMP, BUFFERED_BLOB } mode = COPY_RAW;
    uint64_t src_file_off = 0;
    uint64_t src_copy_len = 0;
    std::vector<uint8_t> blob;
};

bool apply_rp6_dynamic(FILE* fi, uint64_t fileSz, const Rp6PatchSpec& spec, OutWriter& out) {
    Rp6ArchiveHeaders rp;
    if (!read_rp6_headers(fi, fileSz, rp)) return false;

    const uint32_t origEntryCount = static_cast<uint32_t>(rp.entries.size());
    std::unordered_map<uint32_t, std::vector<uint8_t>> secCache;
    std::unordered_map<uint32_t, std::vector<uint8_t>> replacements;
    std::unordered_map<uint32_t, std::vector<uint8_t>> addedEntryData;

    // 1. Prepare FX (0x50) lossless tail merge (preserving existing MGRR HF Blades FX records)
    if (spec.has_fx) {
        uint32_t fxEi = 0;
        std::vector<uint8_t> fxOrig;
        size_t trailerPos = 0;
        bool hasSentinel = false;
        size_t yamatoFxCnt = 0;
        if (!find_fx_entry_index(rp, fxEi)) return false;
        if (!read_rp6_part_cached(fi, rp, fxEi, secCache, fxOrig)) return false;
        if (!scan_fx_blob_yamato(fxOrig, spec.fx_sentinel, spec.fx_added_names, trailerPos, hasSentinel, yamatoFxCnt)) return false;
        if (hasSentinel || yamatoFxCnt > 0) return false;

        std::vector<uint8_t> fxMerged;
        fxMerged.reserve(fxOrig.size() + spec.fx_append_raw.size());
        fxMerged.insert(fxMerged.end(), fxOrig.begin(), fxOrig.begin() + trailerPos);
        fxMerged.insert(fxMerged.end(), spec.fx_append_raw.begin(), spec.fx_append_raw.end());
        fxMerged.insert(fxMerged.end(), fxOrig.begin() + trailerPos, fxOrig.end());
        replacements[fxEi] = std::move(fxMerged);
    }

    // 2. Prepare AnimScript dynamic merges (preserving MGRBlade_* / MGRMura_* tracks & actions!)
    for (const auto& am : spec.anim_merges) {
        auto it = rp.name_to_logical.find(am.logical_name);
        if (it == rp.name_to_logical.end()) return false;
        const Rp6LogicalHeader& lh = rp.logicals[it->second];
        if ((lh.bitfields & 0xFFu) != 2u) return false;
        uint32_t p0Ei = lh.first_resource;
        uint32_t p1Ei = lh.first_resource + 1;
        if (p1Ei >= origEntryCount) return false;

        std::vector<uint8_t> d0, d1;
        ParsedAnimScript parsed;
        if (!read_rp6_part_cached(fi, rp, p0Ei, secCache, d0)) return false;
        if (!read_rp6_part_cached(fi, rp, p1Ei, secCache, d1)) return false;
        if (!parse_compiled_animscript(d0, d1, parsed)) return false;

        std::unordered_set<std::string> existingNames;
        existingNames.reserve(parsed.tracks.size() + am.added_tracks.size());
        for (const auto& t : parsed.tracks) existingNames.insert(t.name);

        // Map action references without shifting any existing vanilla or HF Blades action indices!
        std::vector<int32_t> slotToLocal(am.action_refs.size(), -1);
        for (size_t r = 0; r < am.action_refs.size(); ++r) {
            const auto& ref = am.action_refs[r];
            if (ref.preferred_orig_idx >= 0 &&
                size_t(ref.preferred_orig_idx) < parsed.actions.size() &&
                parsed.actions[size_t(ref.preferred_orig_idx)] == ref.bytes) {
                slotToLocal[r] = ref.preferred_orig_idx;
            } else {
                int32_t found = -1;
                for (size_t k = 0; k < parsed.actions.size(); ++k) {
                    if (parsed.actions[k] == ref.bytes) {
                        found = static_cast<int32_t>(k);
                        break;
                    }
                }
                if (found >= 0) {
                    slotToLocal[r] = found;
                } else {
                    slotToLocal[r] = static_cast<int32_t>(parsed.actions.size());
                    parsed.actions.push_back(ref.bytes);
                }
            }
        }

        for (const auto& at : am.added_tracks) {
            if (existingNames.count(at.name)) return false;
            existingNames.insert(at.name);
            ParsedAnimTrack nt;
            nt.name = at.name;
            std::memcpy(nt.rec_raw, at.rec_raw, 56);
            nt.events = at.events;
            for (auto& ev : nt.events) {
                if (ev.action_idx >= 0) {
                    ev.action_idx = slotToLocal[size_t(ev.action_idx)];
                }
            }
            nt.anm_name = at.anm_name;
            parsed.tracks.push_back(std::move(nt));
        }

        std::vector<uint8_t> newD0, newD1;
        serialize_compiled_animscript(parsed, newD0, newD1);
        replacements[p0Ei] = std::move(newD0);
        replacements[p1Ei] = std::move(newD1);
    }

    secCache.clear();

    // 3. Register new Yamato logical resources (type_id-addressed, Zero-Shift on existing entries)
    for (const auto& add : spec.added_logicals) {
        if (rp.name_to_logical.count(add.name)) return false;
        uint32_t newLi = static_cast<uint32_t>(rp.logicals.size());
        if (newLi > 0xFFFFu) return false;

        uint32_t nameOff = static_cast<uint32_t>(rp.names_block.size());
        rp.names_block.insert(rp.names_block.end(), add.name.begin(), add.name.end());
        rp.names_block.push_back(0);
        rp.names_indices.push_back(nameOff);
        rp.name_to_logical[add.name] = newLi;

        uint32_t firstRes = static_cast<uint32_t>(rp.entries.size());
        rp.logicals.push_back(Rp6LogicalHeader{add.lg_bitfields, newLi, firstRes});

        for (const auto& ps : add.parts) {
            int secIdx = rp.find_section_by_type_id(ps.target_type_id);
            if (secIdx < 0) return false;
            std::vector<uint8_t> rawPart;
            if (!zlib_inflate_exact(ps.z_data.data(), ps.z_data.size(), rawPart, ps.raw_len)) return false;

            uint32_t ei = static_cast<uint32_t>(rp.entries.size());
            uint32_t bf = ((newLi & 0xFFFFu) << 16) | (uint32_t(ps.entry_mid8) << 8) | uint32_t(secIdx);
            rp.entries.push_back(Rp6EntryHeader{bf, 0, ps.raw_len, 0, 0});
            addedEntryData.emplace(ei, std::move(rawPart));
        }

        rp.main.phys_res_count += static_cast<uint32_t>(add.parts.size());
        rp.main.resource_names_count += 1;
        rp.main.resource_names_block_size += static_cast<uint32_t>(add.name.size() + 1);
        rp.main.log_res_count += 1;
    }

    // 4. Rebuild touched sections with strict (32, 16, 8, 4) alignment & 4 MiB streaming
    const size_t tCount = rp.types.size();
    std::vector<Rp6TypeHeader> newTypes(tCount);
    std::vector<PreparedRp6Section> prepared(tCount);

    for (size_t si = 0; si < tCount; ++si) {
        const Rp6TypeHeader& th = rp.types[si];
        std::vector<uint32_t> origEis, newEis;
        for (uint32_t ei = 0; ei < static_cast<uint32_t>(rp.entries.size()); ++ei) {
            if ((rp.entries[ei].bitfields & 0xFFu) == si) {
                if (ei < origEntryCount) origEis.push_back(ei);
                else newEis.push_back(ei);
            }
        }

        bool hasReplace = false;
        for (uint32_t ei : origEis) {
            if (replacements.count(ei)) { hasReplace = true; break; }
        }

        if (!hasReplace && newEis.empty()) {
            uint64_t rawSz = th.compressed_byte_size > 0 ? th.compressed_byte_size : th.data_byte_size;
            prepared[si].mode = PreparedRp6Section::COPY_RAW;
            prepared[si].src_file_off = th.data_file_offset;
            prepared[si].src_copy_len = rawSz;
            newTypes[si] = th;
            newTypes[si].data_file_offset = 0;
            continue;
        }

        std::vector<SectionBlockLayout> blocks;
        std::unordered_map<uint32_t, size_t> offToBlkIdx;
        std::unordered_map<uint32_t, size_t> entryBlkIdx;

        struct OffSize { uint32_t off; uint32_t sz; };
        std::vector<OffSize> uniqOffs;
        for (uint32_t ei : origEis) {
            const Rp6EntryHeader& e = rp.entries[ei];
            auto it = offToBlkIdx.find(e.data_offset);
            if (it == offToBlkIdx.end()) {
                offToBlkIdx[e.data_offset] = uniqOffs.size();
                uniqOffs.push_back({e.data_offset, e.data_byte_size});
            } else if (uniqOffs[it->second].sz != e.data_byte_size) {
                return false;
            }
        }
        std::sort(uniqOffs.begin(), uniqOffs.end(), [](const OffSize& a, const OffSize& b) { return a.off < b.off; });
        blocks.resize(uniqOffs.size());
        offToBlkIdx.clear();
        for (size_t bi = 0; bi < uniqOffs.size(); ++bi) {
            blocks[bi].is_appended = false;
            blocks[bi].orig_offset = uniqOffs[bi].off;
            blocks[bi].orig_size = uniqOffs[bi].sz;
            offToBlkIdx[uniqOffs[bi].off] = bi;
        }
        for (uint32_t ei : origEis) {
            entryBlkIdx[ei] = offToBlkIdx[rp.entries[ei].data_offset];
        }

        // DL1's shared GPU vertex-buffer section (0xF0) hosts both stride-20 static props
        // (e.g. dmc5_plastic_chair) and stride-32 weapon meshes; all vanilla 0xF0 entries
        // use LCM(20, 32) = 160-byte alignment so data_offset % stride == 0 holds even if
        // preceding mods left the tail on a 32-byte-only boundary.
        const uint8_t secTypeId = static_cast<uint8_t>(th.bitfields & 0xFFu);
        const uint32_t align = (secTypeId == 0xF0u) ? 160u : infer_section_align(blocks);

        // Zero-RAM streaming append path for large uncompressed sections (>2GB/3GB safe)
        if (th.compressed_byte_size == 0 && !hasReplace && !newEis.empty()) {
            uint64_t baseLen = th.data_byte_size;
            uint64_t cur = baseLen;
            std::vector<uint8_t> tail;
            for (uint32_t ei : newEis) {
                const std::vector<uint8_t>& partBytes = addedEntryData[ei];
                uint64_t newOff = align_up_u64(cur, align);
                if (newOff > 0xFFFFFFFFull) return false;
                uint64_t pad = newOff - (baseLen + tail.size());
                tail.insert(tail.end(), static_cast<size_t>(pad), 0);
                tail.insert(tail.end(), partBytes.begin(), partBytes.end());
                cur = newOff + partBytes.size();
                rp.entries[ei].data_offset = static_cast<uint32_t>(newOff);
                rp.entries[ei].data_byte_size = static_cast<uint32_t>(partBytes.size());
            }
            uint64_t payloadLen = align_up_u64(cur, align);
            if (payloadLen > 0xFFFFFFFFull) return false;
            tail.insert(tail.end(), static_cast<size_t>(payloadLen - (baseLen + tail.size())), 0);

            uint32_t usedBlocks = static_cast<uint32_t>(blocks.size() + newEis.size());
            if (usedBlocks > 0xFFFFu) return false;

            prepared[si].mode = PreparedRp6Section::STREAM_APPEND_UNCOMP;
            prepared[si].src_file_off = th.data_file_offset;
            prepared[si].src_copy_len = baseLen;
            prepared[si].blob = std::move(tail);

            newTypes[si].bitfields = th.bitfields;
            newTypes[si].data_file_offset = 0;
            newTypes[si].data_byte_size = static_cast<uint32_t>(payloadLen);
            newTypes[si].compressed_byte_size = 0;
            newTypes[si].resource_count = (th.resource_count & 0xFFFF0000u) | (usedBlocks & 0xFFFFu);
            continue;
        }

        // Touched section rebuild (copy-on-write append_replaced=true + deflate level 9)
        for (uint32_t ei : origEis) {
            auto rit = replacements.find(ei);
            if (rit == replacements.end()) continue;
            size_t bi = entryBlkIdx[ei];
            size_t users = 0;
            for (uint32_t oei : origEis) {
                if (entryBlkIdx[oei] == bi) ++users;
            }
            if (users == 1 && rit->second.size() == blocks[bi].orig_size) {
                blocks[bi].replacement = &rit->second;
            } else {
                SectionBlockLayout nb;
                nb.is_appended = true;
                nb.orig_offset = 0;
                nb.orig_size = blocks[bi].orig_size;
                nb.replacement = &rit->second;
                entryBlkIdx[ei] = blocks.size();
                blocks.push_back(nb);
            }
        }
        for (uint32_t ei : newEis) {
            SectionBlockLayout nb;
            nb.is_appended = true;
            nb.orig_offset = 0;
            nb.orig_size = 0;
            nb.replacement = &addedEntryData[ei];
            entryBlkIdx[ei] = blocks.size();
            blocks.push_back(nb);
        }

        uint64_t cur = 0;
        for (auto& blk : blocks) {
            if (!blk.is_appended) {
                if (uint64_t(blk.orig_offset) < cur) return false;
                blk.new_offset = blk.orig_offset;
            } else {
                uint64_t noff = align_up_u64(cur, align);
                if (noff > 0xFFFFFFFFull) return false;
                blk.new_offset = static_cast<uint32_t>(noff);
            }
            cur = uint64_t(blk.new_offset) + uint64_t(blk.effective_size());
        }
        uint64_t payloadLen = align_up_u64(cur, align);
        if (payloadLen > 0xFFFFFFFFull) return false;

        std::vector<uint8_t> origPayload;
        if (!read_rp6_section_payload(fi, th, origPayload)) return false;

        std::vector<uint8_t> newPayload(static_cast<size_t>(payloadLen), 0);
        for (const auto& blk : blocks) {
            uint32_t eff = blk.effective_size();
            if (eff == 0) continue;
            if (blk.replacement) {
                std::memcpy(newPayload.data() + blk.new_offset, blk.replacement->data(), eff);
            } else {
                if (uint64_t(blk.orig_offset) + eff > origPayload.size()) return false;
                std::memcpy(newPayload.data() + blk.new_offset, origPayload.data() + blk.orig_offset, eff);
            }
        }
        std::vector<uint8_t>().swap(origPayload);

        std::unordered_set<size_t> distinctUsedBlocks;
        for (uint32_t ei : origEis) {
            size_t bi = entryBlkIdx[ei];
            rp.entries[ei].data_offset = blocks[bi].new_offset;
            rp.entries[ei].data_byte_size = blocks[bi].effective_size();
            distinctUsedBlocks.insert(bi);
        }
        for (uint32_t ei : newEis) {
            size_t bi = entryBlkIdx[ei];
            rp.entries[ei].data_offset = blocks[bi].new_offset;
            rp.entries[ei].data_byte_size = blocks[bi].effective_size();
            distinctUsedBlocks.insert(bi);
        }
        if (distinctUsedBlocks.size() > 0xFFFFu) return false;

        prepared[si].mode = PreparedRp6Section::BUFFERED_BLOB;
        if (th.compressed_byte_size > 0) {
            if (!zlib_deflate_level9(newPayload.data(), newPayload.size(), prepared[si].blob)) return false;
            std::vector<uint8_t>().swap(newPayload);
            newTypes[si].compressed_byte_size = static_cast<uint32_t>(prepared[si].blob.size());
        } else {
            prepared[si].blob = std::move(newPayload);
            newTypes[si].compressed_byte_size = 0;
        }
        newTypes[si].bitfields = th.bitfields;
        newTypes[si].data_file_offset = 0;
        newTypes[si].data_byte_size = static_cast<uint32_t>(payloadLen);
        newTypes[si].resource_count = (th.resource_count & 0xFFFF0000u) |
                                      (static_cast<uint32_t>(distinctUsedBlocks.size()) & 0xFFFFu);
    }

    addedEntryData.clear();
    replacements.clear();

    // 5. Finalize section file offsets and stream output in 4 MiB chunks
    uint64_t cursor = rp.header_byte_size();
    for (size_t si = 0; si < tCount; ++si) {
        if (cursor > 0xFFFFFFFFull) return false;
        newTypes[si].data_file_offset = static_cast<uint32_t>(cursor);
        uint64_t diskSz = newTypes[si].compressed_byte_size > 0 ? newTypes[si].compressed_byte_size : newTypes[si].data_byte_size;
        cursor += diskSz;
    }

    if (!out.write(&rp.main, sizeof(rp.main))) return false;
    if (tCount > 0 && !out.write(newTypes.data(), tCount * sizeof(Rp6TypeHeader))) return false;
    if (!rp.entries.empty() && !out.write(rp.entries.data(), rp.entries.size() * sizeof(Rp6EntryHeader))) return false;
    if (!rp.logicals.empty() && !out.write(rp.logicals.data(), rp.logicals.size() * sizeof(Rp6LogicalHeader))) return false;
    if (!rp.names_indices.empty() && !out.write(rp.names_indices.data(), rp.names_indices.size() * sizeof(uint32_t))) return false;
    if (!rp.names_block.empty() && !out.write(rp.names_block.data(), rp.names_block.size())) return false;

    const size_t kStreamChunk = 4 * 1024 * 1024;
    std::vector<uint8_t> copyBuf(kStreamChunk);

    for (size_t si = 0; si < tCount; ++si) {
        if (out.written != uint64_t(newTypes[si].data_file_offset)) {
            std::printf("[ERR] Section %zu offset mismatch (written=%llu expected=%u)\n",
                        si, (unsigned long long)out.written, newTypes[si].data_file_offset);
            return false;
        }
        const PreparedRp6Section& ps = prepared[si];
        if (ps.mode == PreparedRp6Section::COPY_RAW || ps.mode == PreparedRp6Section::STREAM_APPEND_UNCOMP) {
            if (_fseeki64(fi, int64_t(ps.src_file_off), SEEK_SET) != 0) return false;
            uint64_t rem = ps.src_copy_len;
            while (rem > 0) {
                size_t n = static_cast<size_t>(rem < kStreamChunk ? rem : kStreamChunk);
                if (std::fread(copyBuf.data(), 1, n, fi) != n) return false;
                if (!out.write(copyBuf.data(), n)) return false;
                rem -= n;
            }
            if (ps.mode == PreparedRp6Section::STREAM_APPEND_UNCOMP && !ps.blob.empty()) {
                if (!out.write(ps.blob.data(), ps.blob.size())) return false;
            }
        } else {
            if (!ps.blob.empty() && !out.write(ps.blob.data(), ps.blob.size())) return false;
        }
        std::vector<uint8_t>().swap(prepared[si].blob);
    }

    return out.written == cursor;
}

// ==================== ABDM (.mp) Coexistence Reader, Checker & Merger ====================
struct AbdmIdxEntry {
    uint32_t hash;
    uint32_t off;
    uint32_t l1;
    uint32_t l2;
};

struct AbdmHeaderInfo {
    uint32_t sec_count = 0;
    uint32_t hdr_off = 0;
    int str_sec_idx = -1;
    int mat_sec_idx = -1;
    uint32_t str_count = 0;
    uint32_t str_table_off = 0;
    uint32_t mat_count = 0;
    uint32_t mat_table_off = 0;
};

bool read_abdm_header_info(FILE* f, uint64_t fileSz, AbdmHeaderInfo& info) {
    if (fileSz < 16 || fileSz > (512ull << 20)) return false;
    if (_fseeki64(f, 0, SEEK_SET) != 0) return false;
    uint8_t top[16];
    if (std::fread(top, 1, 16, f) != 16) return false;
    if (std::memcmp(top, "ABDM", 4) != 0) return false;
    info.sec_count = read_u32_le(top + 4);
    info.hdr_off = read_u32_le(top + 8);
    if (info.sec_count == 0 || info.sec_count > 64) return false;
    if (uint64_t(info.hdr_off) + uint64_t(info.sec_count) * 48 > fileSz) return false;

    if (_fseeki64(f, int64_t(info.hdr_off), SEEK_SET) != 0) return false;
    std::vector<uint8_t> dir(size_t(info.sec_count) * 48);
    if (std::fread(dir.data(), 1, dir.size(), f) != dir.size()) return false;

    info.str_sec_idx = -1;
    info.mat_sec_idx = -1;
    for (uint32_t i = 0; i < info.sec_count; ++i) {
        const uint8_t* p = dir.data() + size_t(i) * 48;
        const void* nul = std::memchr(p, 0, 32);
        size_t nlen = nul ? size_t(static_cast<const uint8_t*>(nul) - p) : 32;
        std::string sname(reinterpret_cast<const char*>(p), nlen);
        uint32_t c1 = read_u32_le(p + 32);
        uint32_t doff = read_u32_le(p + 40);
        if (sname == "strings") {
            info.str_sec_idx = static_cast<int>(i);
            info.str_count = c1;
            info.str_table_off = doff;
        } else if (sname == "materials") {
            info.mat_sec_idx = static_cast<int>(i);
            info.mat_count = c1;
            info.mat_table_off = doff;
        }
    }
    if (info.str_sec_idx < 0 || info.mat_sec_idx < 0) return false;
    if (uint64_t(info.str_table_off) + uint64_t(info.str_count) * 16 > fileSz) return false;
    if (uint64_t(info.mat_table_off) + uint64_t(info.mat_count) * 16 > fileSz) return false;
    return true;
}

TargetState inspect_abdm_state(const std::wstring& targetPath, const AbdmPatchSpec& spec) {
    if (!file_exists_w(targetPath)) return STATE_MISSING;
    uint64_t fileSz = 0;
    if (!get_file_size_w(targetPath, fileSz)) return STATE_INCOMPATIBLE;

    FILE* f = _wfopen(targetPath.c_str(), L"rb");
    if (!f) return STATE_INCOMPATIBLE;
    AbdmHeaderInfo info;
    if (!read_abdm_header_info(f, fileSz, info)) {
        std::fclose(f);
        return STATE_INCOMPATIBLE;
    }

    std::vector<AbdmIdxEntry> strs(info.str_count);
    std::vector<AbdmIdxEntry> mats(info.mat_count);
    if (_fseeki64(f, int64_t(info.str_table_off), SEEK_SET) != 0 ||
        (info.str_count > 0 && std::fread(strs.data(), 16, info.str_count, f) != info.str_count) ||
        _fseeki64(f, int64_t(info.mat_table_off), SEEK_SET) != 0 ||
        (info.mat_count > 0 && std::fread(mats.data(), 16, info.mat_count, f) != info.mat_count)) {
        std::fclose(f);
        return STATE_INCOMPATIBLE;
    }

    // Verify existing index tables are strictly sorted ascending by hash
    for (size_t i = 1; i < strs.size(); ++i) {
        if (strs[i].hash <= strs[i - 1].hash) { std::fclose(f); return STATE_INCOMPATIBLE; }
    }
    for (size_t i = 1; i < mats.size(); ++i) {
        if (mats[i].hash <= mats[i - 1].hash) { std::fclose(f); return STATE_INCOMPATIBLE; }
    }

    std::unordered_set<uint32_t> specStrHashes;
    for (const auto& op : spec.ops) {
        if (op.op_code == 1) specStrHashes.insert(op.hash);
    }

    // Check if any stale Yamato string (from an older Yamato version) exists in strings table
    size_t staleYamatoStrings = 0;
    for (const auto& se : strs) {
        if (se.l1 == 0 || se.l1 > 512 || uint64_t(se.off) + se.l1 > fileSz) continue;
        std::vector<char> sbuf(se.l1);
        if (_fseeki64(f, int64_t(se.off), SEEK_SET) == 0 &&
            std::fread(sbuf.data(), 1, se.l1, f) == se.l1) {
            size_t slen = sbuf.back() == '\0' ? (se.l1 - 1) : se.l1;
            std::string strVal(sbuf.data(), slen);
            if (is_yamato_identifier(strVal) && !specStrHashes.count(se.hash)) {
                ++staleYamatoStrings;
            }
        }
    }

    std::unordered_map<uint32_t, AbdmIdxEntry> matByHash;
    matByHash.reserve(info.mat_count);
    for (const auto& m : mats) matByHash[m.hash] = m;

    size_t matTotal = 0, matPresent = 0;
    bool allBytesMatch = (staleYamatoStrings == 0);
    for (const auto& op : spec.ops) {
        if (op.op_code != 2) continue;
        ++matTotal;
        auto it = matByHash.find(op.hash);
        if (it != matByHash.end()) {
            ++matPresent;
            if (it->second.l1 != op.payload.size() ||
                uint64_t(it->second.off) + it->second.l1 > fileSz) {
                allBytesMatch = false;
            } else {
                std::vector<uint8_t> curBlob(op.payload.size());
                if (_fseeki64(f, int64_t(it->second.off), SEEK_SET) != 0 ||
                    std::fread(curBlob.data(), 1, curBlob.size(), f) != curBlob.size() ||
                    curBlob != op.payload) {
                    allBytesMatch = false;
                }
            }
        }
    }
    std::fclose(f);

    if (matPresent == 0 && staleYamatoStrings == 0) return STATE_READY_BASE;
    if (matPresent == matTotal && allBytesMatch) return STATE_ALREADY_PATCHED;
    return STATE_NEEDS_UPGRADE;
}

bool apply_abdm_dynamic(FILE* fi, uint64_t fileSz, const AbdmPatchSpec& spec, OutWriter& out) {
    AbdmHeaderInfo info;
    if (!read_abdm_header_info(fi, fileSz, info)) return false;

    std::vector<uint8_t> buf(static_cast<size_t>(fileSz));
    if (_fseeki64(fi, 0, SEEK_SET) != 0) return false;
    if (std::fread(buf.data(), 1, buf.size(), fi) != buf.size()) return false;

    std::vector<AbdmIdxEntry> strEntries(info.str_count);
    std::vector<AbdmIdxEntry> matEntries(info.mat_count);
    if (info.str_count > 0) std::memcpy(strEntries.data(), buf.data() + info.str_table_off, size_t(info.str_count) * 16);
    if (info.mat_count > 0) std::memcpy(matEntries.data(), buf.data() + info.mat_table_off, size_t(info.mat_count) * 16);

    std::unordered_set<uint32_t> strHashes, matHashes;
    strHashes.reserve(info.str_count + 64);
    matHashes.reserve(info.mat_count + 64);
    for (const auto& e : strEntries) strHashes.insert(e.hash);
    for (const auto& e : matEntries) matHashes.insert(e.hash);

    // Zero-Shift append: all vanilla & MGRR HF Blades string/material payloads stay at exact offsets!
    for (const auto& op : spec.ops) {
        if (op.op_code == 1) {
            if (strHashes.count(op.hash)) continue;
            uint32_t off = static_cast<uint32_t>(buf.size());
            uint32_t len = static_cast<uint32_t>(op.payload.size());
            buf.insert(buf.end(), op.payload.begin(), op.payload.end());
            strEntries.push_back({op.hash, off, len, len});
            strHashes.insert(op.hash);
        } else if (op.op_code == 2) {
            if (matHashes.count(op.hash)) return false;
            while (buf.size() % 4 != 0) buf.push_back(0);
            uint32_t moff = static_cast<uint32_t>(buf.size());
            uint32_t mlen = static_cast<uint32_t>(op.payload.size());
            buf.insert(buf.end(), op.payload.begin(), op.payload.end());
            matEntries.push_back({op.hash, moff, mlen, mlen});
            matHashes.insert(op.hash);
        }
    }

    // Resort merged index tables strictly ascending by crc32(s, 0x811C9DC5) unsigned 32-bit hash
    std::sort(strEntries.begin(), strEntries.end(), [](const AbdmIdxEntry& a, const AbdmIdxEntry& b) { return a.hash < b.hash; });
    std::sort(matEntries.begin(), matEntries.end(), [](const AbdmIdxEntry& a, const AbdmIdxEntry& b) { return a.hash < b.hash; });

    while (buf.size() % 4 != 0) buf.push_back(0);
    uint32_t newStrTableOff = static_cast<uint32_t>(buf.size());
    size_t strTabBytes = strEntries.size() * sizeof(AbdmIdxEntry);
    buf.resize(buf.size() + strTabBytes);
    if (strTabBytes > 0) std::memcpy(buf.data() + newStrTableOff, strEntries.data(), strTabBytes);

    uint32_t newMatTableOff = static_cast<uint32_t>(buf.size());
    size_t matTabBytes = matEntries.size() * sizeof(AbdmIdxEntry);
    buf.resize(buf.size() + matTabBytes);
    if (matTabBytes > 0) std::memcpy(buf.data() + newMatTableOff, matEntries.data(), matTabBytes);

    uint8_t* strHdr = buf.data() + info.hdr_off + size_t(info.str_sec_idx) * 48 + 32;
    write_u32_le(strHdr + 0, static_cast<uint32_t>(strEntries.size()));
    write_u32_le(strHdr + 4, static_cast<uint32_t>(strEntries.size()));
    write_u32_le(strHdr + 8, newStrTableOff);

    uint8_t* matHdr = buf.data() + info.hdr_off + size_t(info.mat_sec_idx) * 48 + 32;
    write_u32_le(matHdr + 0, static_cast<uint32_t>(matEntries.size()));
    write_u32_le(matHdr + 4, static_cast<uint32_t>(matEntries.size()));
    write_u32_le(matHdr + 8, newMatTableOff);

    return out.write(buf.data(), buf.size());
}

// ==================== Spec-Free Yamato Marker Detector (for --uninstall fallback) ====================
bool container_has_any_yamato_marker(const std::wstring& path) {
    uint64_t sz = 0;
    if (!get_file_size_w(path, sz) || sz < 16) return false;
    FILE* f = _wfopen(path.c_str(), L"rb");
    if (!f) return false;

    char magic[4]{};
    if (std::fread(magic, 1, 4, f) != 4) { std::fclose(f); return false; }

    if (std::memcmp(magic, "RP6L", 4) == 0) {
        Rp6ArchiveHeaders rp;
        if (read_rp6_headers(f, sz, rp)) {
            for (const auto& kv : rp.name_to_logical) {
                if (is_yamato_identifier(kv.first)) { std::fclose(f); return true; }
            }
            std::unordered_map<uint32_t, std::vector<uint8_t>> secCache;
            uint32_t fxEi = 0;
            if (find_fx_entry_index(rp, fxEi)) {
                std::vector<uint8_t> fxBytes;
                size_t tr = 0, cnt = 0;
                bool hs = false;
                std::unordered_set<std::string> emptySet;
                if (read_rp6_part_cached(f, rp, fxEi, secCache, fxBytes) &&
                    scan_fx_blob_yamato(fxBytes, "", emptySet, tr, hs, cnt) && cnt > 0) {
                    std::fclose(f);
                    return true;
                }
            }
            auto ait = rp.name_to_logical.find("anims_player");
            if (ait != rp.name_to_logical.end()) {
                const Rp6LogicalHeader& lh = rp.logicals[ait->second];
                if ((lh.bitfields & 0xFFu) == 2u && uint64_t(lh.first_resource) + 2 <= rp.entries.size()) {
                    std::vector<uint8_t> d0, d1;
                    ParsedAnimScript parsed;
                    if (read_rp6_part_cached(f, rp, lh.first_resource, secCache, d0) &&
                        read_rp6_part_cached(f, rp, lh.first_resource + 1, secCache, d1) &&
                        parse_compiled_animscript(d0, d1, parsed)) {
                        for (const auto& t : parsed.tracks) {
                            if (is_yamato_identifier(t.name)) { std::fclose(f); return true; }
                        }
                    }
                }
            }
        }
    } else if (std::memcmp(magic, "ABDM", 4) == 0) {
        AbdmHeaderInfo info;
        if (read_abdm_header_info(f, sz, info)) {
            std::vector<AbdmIdxEntry> strs(info.str_count);
            if (_fseeki64(f, int64_t(info.str_table_off), SEEK_SET) == 0 &&
                (info.str_count == 0 || std::fread(strs.data(), 16, info.str_count, f) == info.str_count)) {
                for (const auto& se : strs) {
                    if (se.l1 == 0 || se.l1 > 512 || uint64_t(se.off) + se.l1 > sz) continue;
                    std::vector<char> sbuf(se.l1);
                    if (_fseeki64(f, int64_t(se.off), SEEK_SET) == 0 &&
                        std::fread(sbuf.data(), 1, se.l1, f) == se.l1) {
                        size_t slen = sbuf.back() == '\0' ? (se.l1 - 1) : se.l1;
                        if (is_yamato_identifier(std::string(sbuf.data(), slen))) {
                            std::fclose(f);
                            return true;
                        }
                    }
                }
            }
        }
    }

    std::fclose(f);
    return false;
}

// ==================== Coexistence Incremental Apply & Uninstall Engine ====================
TargetState inspect_entry_state(const ContainerPatchEntry& ce, const std::wstring& path) {
    if (ce.format == 1) return inspect_rp6_state(path, ce.rp6);
    return inspect_abdm_state(path, ce.abdm);
}

int build_patched_container(const ContainerPatchEntry& ce,
                            const std::wstring& baseSrcPath,
                            const std::wstring& outPath,
                            uint64_t& outSize,
                            uint8_t outSha[32]) {
    TargetState srcState = inspect_entry_state(ce, baseSrcPath);
    if (srcState != STATE_READY_BASE) {
        std::printf("[ERR] Base container is not a clean pre-Yamato state (state=%d): %s\n",
                    int(srcState), wide_to_utf8(baseSrcPath).c_str());
        return 20;
    }
    uint64_t srcSz = 0;
    if (!get_file_size_w(baseSrcPath, srcSz)) return 3;

    FILE* fi = _wfopen(baseSrcPath.c_str(), L"rb");
    if (!fi) {
        std::printf("[ERR] Cannot open base container for reading.\n");
        return 3;
    }
    OutWriter out;
    if (!out.open(outPath)) {
        std::fclose(fi);
        std::printf("[ERR] Cannot open temp output file for writing (errno=%d win32=%lu).\n", errno, (unsigned long)GetLastError());
        return 3;
    }

    bool ok = (ce.format == 1)
                ? apply_rp6_dynamic(fi, srcSz, ce.rp6, out)
                : apply_abdm_dynamic(fi, srcSz, ce.abdm, out);
    std::fclose(fi);

    if (!ok) {
        out.abort_and_close(outPath);
        std::printf("[ERR] Failed while injecting incremental Yamato container patch.\n");
        return 4;
    }

    outSize = out.written;
    if (!out.finish(outSha)) {
        cleanup_temp_artifact(outPath);
        std::printf("[ERR] Failed flushing patched output archive.\n");
        return 4;
    }

    TargetState postState = inspect_entry_state(ce, outPath);
    if (postState != STATE_ALREADY_PATCHED) {
        cleanup_temp_artifact(outPath);
        std::printf("[ERR] Post-write structural verification failed (state=%d).\n", int(postState));
        return 5;
    }
    return 0;
}

// Incremental multi-mod coexistence apply for a single target file:
//   1. Never overwrites an existing .backup-vanilla; creates .backup-vanilla if absent & active file has no Yamato markers.
//   2. Only creates .backup-pre-yamato when active file does NOT yet contain Yamato markers (preserving HF Blades!).
//   3. If active file ALREADY contains Yamato markers (reinstall/upgrade), rolls back base read to .backup-pre-yamato
//      (falling back to .backup-vanilla if .backup-pre-yamato is missing) and executes deterministic Zero-Shift append.
int apply_incremental_target(const ContainerPatchEntry& ce, const std::wstring& targetPath, const char* label) {
    if (!file_exists_w(targetPath)) {
        if ((ce.flags & kTargetFlagOptional) != 0) {
            std::printf("[SKIP] Optional container not present: %s\n", label);
            return 0;
        }
        std::printf("[ERR] Target container missing: %s\n", label);
        return 10;
    }

    TargetState curState = inspect_entry_state(ce, targetPath);
    if (curState == STATE_INCOMPATIBLE) {
        std::printf("[ERR] Corrupt or incompatible container format: %s\n", label);
        return 20;
    }

    const std::wstring vanillaBk   = targetPath + L".backup-vanilla";
    const std::wstring preYamatoBk = targetPath + L".backup-pre-yamato";

    uint64_t activeSz = 0;
    if (!get_file_size_w(targetPath, activeSz)) return 3;

    // 1. Preserve shared .backup-vanilla baseline (NEVER overwrite an existing .backup-vanilla!)
    if (!file_exists_w(vanillaBk) && curState == STATE_READY_BASE) {
        if (!copy_file_verified(targetPath, vanillaBk, activeSz)) {
            std::printf("[ERR] Failed creating .backup-vanilla for %s\n", label);
            return 3;
        }
    }

    std::wstring baseSrcPath;
    bool isReapply = false;

    if (curState == STATE_READY_BASE) {
        // Active container has NO Yamato markers yet (either pure vanilla OR HF Blades installed).
        // Save exact pre-Yamato snapshot so --uninstall restores HF Blades 100% intact!
        if (!copy_file_verified(targetPath, preYamatoBk, activeSz)) {
            std::printf("[ERR] Failed creating .backup-pre-yamato for %s\n", label);
            return 3;
        }
        baseSrcPath = preYamatoBk;
    } else {
        // Active container ALREADY contains Yamato markers (reinstall or upgrade):
        // Roll back base state to .backup-pre-yamato (if valid) before Zero-Shift tail append!
        isReapply = true;
        if (file_exists_w(preYamatoBk) && inspect_entry_state(ce, preYamatoBk) == STATE_READY_BASE) {
            baseSrcPath = preYamatoBk;
        } else if (file_exists_w(vanillaBk) && inspect_entry_state(ce, vanillaBk) == STATE_READY_BASE) {
            uint64_t vSz = 0;
            if (!get_file_size_w(vanillaBk, vSz) || !copy_file_verified(vanillaBk, preYamatoBk, vSz)) {
                std::printf("[ERR] Failed seeding .backup-pre-yamato from .backup-vanilla for %s\n", label);
                return 3;
            }
            baseSrcPath = preYamatoBk;
        } else if (curState == STATE_ALREADY_PATCHED) {
            std::printf("[SKIP] %s already patched (no pre-yamato backup found)\n", label);
            return 0;
        } else {
            std::printf("[ERR] Cannot upgrade %s without valid .backup-pre-yamato or .backup-vanilla\n", label);
            return 20;
        }
    }

    std::wstring tmpOut = targetPath + L".tmp-ymt-patch";
    uint64_t writtenSz = 0;
    uint8_t outSha[32];
    int brc = build_patched_container(ce, baseSrcPath, tmpOut, writtenSz, outSha);
    if (brc != 0) return brc;

    if (!atomic_replace_with_retry(tmpOut, targetPath)) {
        cleanup_temp_artifact(tmpOut);
        std::printf("[ERR] Cannot replace %s (ensure DyingLightGame.exe is closed).\n", label);
        return 6;
    }

    std::printf("[OK] %s %s (%llu B, sha256:%s)\n",
                isReapply ? "Re-applied from .backup-pre-yamato:" : "Incrementally patched:",
                label,
                (unsigned long long)writtenSz,
                hex_short(outSha).c_str());
    return 0;
}

int restore_single_target(const std::wstring& targetPath, const char* label, bool& outDidRestore) {
    outDidRestore = false;
    const std::wstring preYamatoBk = targetPath + L".backup-pre-yamato";
    const std::wstring vanillaBk   = targetPath + L".backup-vanilla";

    if (file_exists_w(preYamatoBk)) {
        uint64_t bkSz = 0;
        if (!get_file_size_w(preYamatoBk, bkSz) || bkSz == 0) {
            std::printf("[ERR] .backup-pre-yamato is empty or unreadable: %s\n", label);
            return 3;
        }
        // MoveFileExW atomically restores targetPath AND removes .backup-pre-yamato in one operation!
        if (!atomic_replace_with_retry(preYamatoBk, targetPath)) {
            std::printf("[ERR] Failed restoring .backup-pre-yamato for %s\n", label);
            return 6;
        }
        uint8_t sha[32];
        if (compute_full_sha256(targetPath, sha)) {
            std::printf("[OK] Restored .backup-pre-yamato -> %s (%llu B, sha256:%s)\n",
                        label, (unsigned long long)bkSz, hex_short(sha).c_str());
        } else {
            std::printf("[OK] Restored .backup-pre-yamato -> %s (%llu B)\n", label, (unsigned long long)bkSz);
        }
        outDidRestore = true;
        return 0;
    }

    if (file_exists_w(targetPath) && container_has_any_yamato_marker(targetPath)) {
        if (!file_exists_w(vanillaBk)) {
            std::printf("[ERR] %s contains Yamato markers, but neither .backup-pre-yamato nor .backup-vanilla exists.\n", label);
            return 20;
        }
        uint64_t vSz = 0;
        if (!get_file_size_w(vanillaBk, vSz) || vSz == 0) {
            std::printf("[ERR] .backup-vanilla is empty or unreadable: %s\n", label);
            return 3;
        }
        // Copy (do NOT delete shared .backup-vanilla!) so other mods sharing .backup-vanilla stay healthy
        if (!copy_file_verified(vanillaBk, targetPath, vSz)) {
            std::printf("[ERR] Failed fallback restore from .backup-vanilla for %s\n", label);
            return 6;
        }
        uint8_t sha[32];
        if (compute_full_sha256(targetPath, sha)) {
            std::printf("[OK] Fallback restored .backup-vanilla -> %s (%llu B, sha256:%s)\n",
                        label, (unsigned long long)vSz, hex_short(sha).c_str());
        } else {
            std::printf("[OK] Fallback restored .backup-vanilla -> %s (%llu B)\n", label, (unsigned long long)vSz);
        }
        outDidRestore = true;
        return 0;
    }

    return 0;
}

// ==================== High-Level CLI Commands ====================
int cmd_install_bundle(const std::wstring& dl1Dir, const std::wstring& bundlePath) {
    if (!dir_exists_w(dl1Dir)) {
        std::printf("[ERR] Dying Light directory not found: %s\n", wide_to_utf8(dl1Dir).c_str());
        return 2;
    }
    std::vector<ContainerPatchEntry> entries;
    int lrc = load_ymtp_bundle(bundlePath, entries);
    if (lrc != 0) return lrc;

    std::printf("[INFO] Installing YMTP bundle (%zu container target(s))...\n", entries.size());
    for (const auto& ce : entries) {
        std::wstring targetPath = join_win_path(dl1Dir, ce.rel_path_w);
        int rc = apply_incremental_target(ce, targetPath, ce.rel_path_norm.c_str());
        if (rc != 0) return rc;
    }
    std::printf("[DONE] Yamato incremental container installation complete.\n");
    return 0;
}

int cmd_status_bundle(const std::wstring& dl1Dir, const std::wstring& bundlePath) {
    std::vector<ContainerPatchEntry> entries;
    int lrc = load_ymtp_bundle(bundlePath, entries);
    if (lrc != 0) return lrc;

    int overall = 0;
    for (const auto& ce : entries) {
        std::wstring targetPath = join_win_path(dl1Dir, ce.rel_path_w);
        TargetState st = inspect_entry_state(ce, targetPath);
        if (st == STATE_MISSING && (ce.flags & kTargetFlagOptional) != 0) {
            std::printf("[OPT-MISSING] %s\n", ce.rel_path_norm.c_str());
            continue;
        }
        const char* tag = "INCOMPATIBLE";
        if (st == STATE_ALREADY_PATCHED) tag = "PATCHED";
        else if (st == STATE_READY_BASE) tag = "READY_BASE";
        else if (st == STATE_NEEDS_UPGRADE) tag = "NEEDS_UPGRADE";
        else if (st == STATE_MISSING) tag = "MISSING";
        std::printf("[%s] %s\n", tag, ce.rel_path_norm.c_str());
        if (st != STATE_ALREADY_PATCHED && overall == 0) overall = int(st);
    }
    return overall;
}

void collect_data_dirs_for_uninstall(const std::wstring& dl1Dir, std::vector<std::wstring>& outDirs) {
    std::wstring dwData = join_win_path(dl1Dir, L"DW\\Data");
    if (dir_exists_w(dwData)) outDirs.push_back(dwData);

    std::wstring pattern = join_win_path(dl1Dir, L"DW_DLC*");
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0 &&
                std::wcscmp(fd.cFileName, L".") != 0 && std::wcscmp(fd.cFileName, L"..") != 0) {
                std::wstring dlcData = join_win_path(join_win_path(dl1Dir, fd.cFileName), L"Data");
                if (dir_exists_w(dlcData)) outDirs.push_back(dlcData);
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
}

int cmd_uninstall_dir(const std::wstring& dl1Dir) {
    if (!dir_exists_w(dl1Dir)) {
        std::printf("[ERR] Dying Light directory not found: %s\n", wide_to_utf8(dl1Dir).c_str());
        return 2;
    }

    std::vector<std::wstring> dataDirs;
    collect_data_dirs_for_uninstall(dl1Dir, dataDirs);

    const std::wstring preSuffix = L".backup-pre-yamato";
    std::vector<std::wstring> candidateTargets;
    std::unordered_set<std::wstring> seenLower;

    auto addCandidate = [&](const std::wstring& fullTarget) {
        std::wstring key = fullTarget;
        for (wchar_t& ch : key) ch = static_cast<wchar_t>(std::towlower(ch));
        if (seenLower.insert(key).second) {
            candidateTargets.push_back(fullTarget);
        }
    };

    for (const auto& d : dataDirs) {
        std::wstring pat = join_win_path(d, L"*");
        WIN32_FIND_DATAW fd{};
        HANDLE h = FindFirstFileW(pat.c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) continue;
        do {
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) continue;
            std::wstring fname = fd.cFileName;
            std::wstring full = join_win_path(d, fname);
            if (ends_with_w(fname, preSuffix)) {
                addCandidate(full.substr(0, full.size() - preSuffix.size()));
            } else if (ends_with_w(fname, L".rpack") || ends_with_w(fname, L".mp")) {
                addCandidate(full);
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }

    size_t restoredCount = 0;
    for (const auto& target : candidateTargets) {
        std::string label = wide_to_utf8(target);
        bool didRestore = false;
        int rc = restore_single_target(target, label.c_str(), didRestore);
        if (rc != 0) return rc;
        if (didRestore) ++restoredCount;
    }

    if (restoredCount == 0) {
        std::printf("[SKIP] No Yamato container patches found to uninstall.\n");
    } else {
        std::printf("[DONE] Uninstalled Yamato from %zu container(s); foreign mods preserved intact.\n", restoredCount);
    }
    return 0;
}

int cmd_pack_bundle(const std::wstring& outBundlePath, int specArgCount, wchar_t** specArgs) {
    if (specArgCount <= 0) return 1;
    std::vector<uint8_t> body;
    uint32_t targetCount = 0;

    for (int i = 0; i < specArgCount; ++i) {
        std::wstring arg = specArgs[i];
        size_t eq = arg.find(L'=');
        if (eq == std::wstring::npos || eq == 0 || eq + 1 >= arg.size()) {
            std::printf("[ERR] Invalid --pack-bundle item (expected [?]rel_path=single.ymtp)\n");
            return 1;
        }
        std::wstring relRawW = arg.substr(0, eq);
        std::wstring singlePath = arg.substr(eq + 1);
        uint8_t flags = 0;
        if (!relRawW.empty() && relRawW.front() == L'?') {
            flags |= kTargetFlagOptional;
            relRawW.erase(relRawW.begin());
        } else if (relRawW.size() > 4 && _wcsnicmp(relRawW.c_str(), L"opt:", 4) == 0) {
            flags |= kTargetFlagOptional;
            relRawW.erase(0, 4);
        }
        std::wstring normW;
        std::string normUtf8;
        if (!normalize_safe_rel_path(wide_to_utf8(relRawW), normW, normUtf8) || normUtf8.size() > 0xFFFFu) {
            std::printf("[ERR] Invalid relative path in --pack-bundle.\n");
            return 1;
        }

        ContainerPatchEntry ce;
        int lrc = load_single_ymtp(singlePath, ce);
        if (lrc != 0) return lrc;

        uint16_t pathLen = static_cast<uint16_t>(normUtf8.size());
        uint32_t specLen = static_cast<uint32_t>(ce.raw_spec_body.size());
        size_t off = body.size();
        body.resize(off + 2 + pathLen + 1 + 1 + 4 + specLen);
        std::memcpy(body.data() + off, &pathLen, 2); off += 2;
        std::memcpy(body.data() + off, normUtf8.data(), pathLen); off += pathLen;
        body[off++] = ce.format;
        body[off++] = flags;
        std::memcpy(body.data() + off, &specLen, 4); off += 4;
        if (specLen > 0) std::memcpy(body.data() + off, ce.raw_spec_body.data(), specLen);
        ++targetCount;
    }

    YmtpBundleHeaderV1 hdr{};
    std::memcpy(hdr.magic, "YMTP", 4);
    hdr.version = 1;
    hdr.format = 0;
    hdr.target_count = targetCount;
    sha256_buffer(body.data(), body.size(), hdr.body_sha);

    std::wstring tmp = outBundlePath + L".tmp-ymtp";
    OutWriter out;
    if (!out.open(tmp)) {
        std::printf("[ERR] Cannot open bundle temp file for write: %s (errno=%d win32=%lu)\n",
                    wide_to_utf8(tmp).c_str(), errno, (unsigned long)GetLastError());
        return 3;
    }
    if (!out.write(&hdr, sizeof(hdr)) || !out.write(body.data(), body.size())) {
        out.abort_and_close(tmp);
        return 4;
    }
    uint8_t fullSha[32];
    if (!out.finish(fullSha) || !atomic_replace_with_retry(tmp, outBundlePath)) {
        cleanup_temp_artifact(tmp);
        return 4;
    }
    std::printf("[OK] Packed YMTP bundle (%u target(s), %llu B, sha256:%s)\n",
                targetCount, (unsigned long long)out.written, hex_short(fullSha).c_str());
    return 0;
}

// Single-container commands (compatible with check / build / apply / restore scripts)
int cmd_single_check(const std::wstring& patchPath, const std::wstring& targetPath) {
    ContainerPatchEntry ce;
    int lrc = load_single_ymtp(patchPath, ce);
    if (lrc != 0) return lrc;
    TargetState st = inspect_entry_state(ce, targetPath);
    if (st == STATE_MISSING) return 10;
    if (st == STATE_ALREADY_PATCHED) { std::printf("[SKIP] Already patched\n"); return 0; }
    if (st == STATE_READY_BASE) { std::printf("[READY] Compatible base container (vanilla or foreign-modded)\n"); return 1; }
    if (st == STATE_NEEDS_UPGRADE) { std::printf("[UPGRADE] Existing Yamato entries need refresh from .backup-pre-yamato\n"); return 2; }
    std::printf("[MISMATCH] Corrupt or unrecognized container format.\n");
    return 20;
}

int cmd_single_build(const std::wstring& patchPath, const std::wstring& baseSrcPath, const std::wstring& outPath) {
    ContainerPatchEntry ce;
    int lrc = load_single_ymtp(patchPath, ce);
    if (lrc != 0) return lrc;
    uint64_t writtenSz = 0;
    uint8_t outSha[32];
    int brc = build_patched_container(ce, baseSrcPath, outPath, writtenSz, outSha);
    if (brc != 0) return brc;
    std::printf("[OK] Patched (%llu B, sha256:%s)\n", (unsigned long long)writtenSz, hex_short(outSha).c_str());
    return 0;
}

int cmd_single_apply(const std::wstring& patchPath, const std::wstring& targetPath) {
    ContainerPatchEntry ce;
    int lrc = load_single_ymtp(patchPath, ce);
    if (lrc != 0) return lrc;
    std::string label = wide_to_utf8(targetPath);
    return apply_incremental_target(ce, targetPath, label.c_str());
}

int cmd_single_restore(const std::wstring& targetPath) {
    std::string label = wide_to_utf8(targetPath);
    bool did = false;
    int rc = restore_single_target(targetPath, label.c_str(), did);
    if (rc == 0 && !did) std::printf("[SKIP] Nothing to restore for %s\n", label.c_str());
    return rc;
}

void print_usage() {
    std::printf(
        "Usage:\n"
        "  yamato_patcher.exe --install     <dl1_dir> <bundle.ymtp>\n"
        "  yamato_patcher.exe --uninstall   <dl1_dir>\n"
        "  yamato_patcher.exe --status      <dl1_dir> <bundle.ymtp>\n"
        "  yamato_patcher.exe --pack-bundle <out.ymtp> [?]rel_path=single.ymtp ...\n"
        "  yamato_patcher.exe check         <single.ymtp> <target_file>\n"
        "  yamato_patcher.exe build         <single.ymtp> <base_src> <out_file>\n"
        "  yamato_patcher.exe apply         <single.ymtp> <target_file>\n"
        "  yamato_patcher.exe restore       <target_file>\n");
}

} // namespace

// Disable MinGW-w64 / MSVCRT startup wildcard globbing so CLI arguments are passed verbatim
int _CRT_glob = 0;

extern "C" int wmain(int argc, wchar_t** argv) {
    if (!argv || argc < 3) {
        print_usage();
        return 1;
    }

    std::wstring mode = argv[1];
    if (mode == L"--install" && argc == 4) {
        return cmd_install_bundle(argv[2], argv[3]);
    }
    if (mode == L"--uninstall" && argc == 3) {
        return cmd_uninstall_dir(argv[2]);
    }
    if (mode == L"--status" && argc == 4) {
        return cmd_status_bundle(argv[2], argv[3]);
    }
    if (mode == L"--pack-bundle" && argc >= 4) {
        return cmd_pack_bundle(argv[2], argc - 3, argv + 3);
    }
    if (mode == L"check" && argc == 4) {
        return cmd_single_check(argv[2], argv[3]);
    }
    if (mode == L"build" && argc == 5) {
        return cmd_single_build(argv[2], argv[3], argv[4]);
    }
    if (mode == L"apply" && argc == 4) {
        return cmd_single_apply(argv[2], argv[3]);
    }
    if (mode == L"restore" && argc == 3) {
        return cmd_single_restore(argv[2]);
    }

    print_usage();
    return 1;
}
