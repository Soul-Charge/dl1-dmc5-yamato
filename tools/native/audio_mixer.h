#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <mmsystem.h>
#include <mmreg.h>
#include <ksmedia.h>
#include <objbase.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <audiopolicy.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

// Zero-dependency 16-voice polyphonic WASAPI Shared Mode software mixer (44.1 kHz Stereo source).
//
// Why Host-Process Session Mirroring instead of WinMM waveOut or DEVINTERFACE_AUDIO_RENDER:
//   1. Legacy WinMM waveOut(WAVE_MAPPER) binds to the system global speaker at startup and ignores
//      per-app device routing and mid-game switches.
//   2. Live probing on Windows 10/11 proved that ActivateAudioInterfaceAsync(DEVINTERFACE_AUDIO_RENDER)
//      also short-circuits to the global system default speaker even when DyingLightGame.exe's FMOD
//      engine is actively outputting to a per-app routed endpoint like "CABLE-B Input (VB-Audio Cable B)".
//   3. By scanning active render endpoints via documented IMMDeviceEnumerator + IAudioSessionManager2
//      for an AudioSessionStateActive session belonging to GetCurrentProcessId(), this mixer binds
//      directly to the EXACT IMMDevice that the host game's FMOD engine is outputting to (and shares
//      its default AudioSessionGuid=nullptr volume slider), plus polls other endpoints every ~800ms
//      to follow live mid-game output switches automatically!

namespace yamato_wasapi_detail {

static constexpr GUID kIidIAgileObject = {
    0x94ea2b94, 0xe9cc, 0x49e0, {0xc0, 0xff, 0xee, 0x64, 0xca, 0x8f, 0x5b, 0x90}
};
static constexpr GUID kSubFormatIeeeFloat = {
    0x00000003, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}
};
static constexpr GUID kSubFormatPcm = {
    0x00000001, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}
};
// PKEY_Device_FriendlyName = {a45c254e-df1c-4efd-8020-67d146a850e0}, 14
static constexpr PROPERTYKEY kPkeyDeviceFriendlyName = {
    {0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14
};

static constexpr DWORD kStreamFlagEventCallback  = 0x00040000u;
static constexpr DWORD kStreamFlagAutoConvertPcm = 0x80000000u;
static constexpr DWORD kStreamFlagSrcDefaultQual = 0x08000000u;

class DefaultDeviceNotif final : public IMMNotificationClient {
public:
    explicit DefaultDeviceNotif(std::atomic<bool>* flag) : reconnectFlag_(flag) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (IsEqualIID(riid, __uuidof(IUnknown)) ||
            IsEqualIID(riid, __uuidof(IMMNotificationClient)) ||
            IsEqualIID(riid, kIidIAgileObject)) {
            *ppv = static_cast<IMMNotificationClient*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return static_cast<ULONG>(refCount_.fetch_add(1, std::memory_order_relaxed) + 1);
    }

    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = static_cast<ULONG>(refCount_.fetch_sub(1, std::memory_order_acq_rel) - 1);
        if (r == 0) delete this;
        return r;
    }

    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override { return S_OK; }

    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR) override {
        if (flow == eRender && (role == eConsole || role == eMultimedia) && reconnectFlag_) {
            reconnectFlag_->store(true, std::memory_order_release);
        }
        return S_OK;
    }

private:
    std::atomic<LONG> refCount_{1};
    std::atomic<bool>* reconnectFlag_ = nullptr;
};

} // namespace yamato_wasapi_detail

class PolyAudioPool {
public:
    using LogCallback = void(*)(const char* msg);

    struct SoundClip {
        std::vector<int16_t> pcmStereo; // interleaved L, R @ 44100 Hz
        std::shared_ptr<const std::vector<int16_t>> sharedPcm;
        WAVEFORMATEX fmt{};
    };

    // Extended playback options for PlayEx(): looping, smooth fades and 3D spatialization.
    // Defaults reproduce the classic Play() behaviour (one shot, no fade, centred, full gain).
    struct PlayOptions {
        float volume    = 1.0f;
        float pitch     = 1.0f;
        int   tag       = 0;
        bool  loop      = false;              // wrap back to frame 0 when the clip ends
        float fadeInSec = 0.0f;               // smooth fade-in applied at voice start
        bool  spatial3D = false;              // distance attenuation + horizontal pan
        float worldPos[3] = { 0.0f, 0.0f, 0.0f };
        float refDist   = 6.0f;               // distance where the attenuation reaches 0.5
        float maxDist   = 28.0f;              // beyond this range the voice is silent
    };

    void SetLogCallback(LogCallback cb) {
        logCb_.store(cb, std::memory_order_release);
    }

    bool Init(int numVoices = 16) {
        if (inited_) return true;
        if (numVoices < 1) numVoices = 16;

        InitializeCriticalSection(&cs_);
        csInited_ = true;

        voices_.clear();
        voices_.resize(static_cast<size_t>(numVoices));

        stopEvent_  = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        readyEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!stopEvent_ || !readyEvent_) {
            CleanupEvents();
            DeleteCriticalSection(&cs_);
            csInited_ = false;
            return false;
        }

        stopRequested_.store(false, std::memory_order_release);
        defaultChanged_.store(false, std::memory_order_release);
        std::snprintf(backendStatus_, sizeof(backendStatus_), "WASAPI(starting)");

        thread_ = CreateThread(nullptr, 0, &PolyAudioPool::MixerThreadEntry, this, 0, nullptr);
        if (!thread_) {
            CleanupEvents();
            DeleteCriticalSection(&cs_);
            csInited_ = false;
            return false;
        }

        // Wait briefly for initial endpoint discovery & activation so startup log reflects the live route.
        WaitForSingleObject(readyEvent_, 1000);
        inited_ = true;
        return true;
    }

    void Shutdown() {
        if (!csInited_) return;
        stopRequested_.store(true, std::memory_order_release);
        if (stopEvent_) SetEvent(stopEvent_);
        if (thread_) {
            WaitForSingleObject(thread_, 1000);
            CloseHandle(thread_);
            thread_ = nullptr;
        }
        EnterCriticalSection(&cs_);
        voices_.clear();
        inited_ = false;
        LeaveCriticalSection(&cs_);

        CleanupEvents();
        DeleteCriticalSection(&cs_);
        csInited_ = false;
    }

    const char* GetBackendStatus() const {
        return backendStatus_;
    }

    static bool LoadWav44kStereo(const char* path, SoundClip& outClip) {
        outClip.pcmStereo.clear();
        outClip.sharedPcm.reset();
        FILE* fp = std::fopen(path, "rb");
        if (!fp) return false;
        std::fseek(fp, 0, SEEK_END);
        long fsize = std::ftell(fp);
        std::fseek(fp, 0, SEEK_SET);
        if (fsize < 44 || fsize > 32 * 1024 * 1024) {
            std::fclose(fp);
            return false;
        }
        std::vector<uint8_t> raw(static_cast<size_t>(fsize));
        if (std::fread(raw.data(), 1, raw.size(), fp) != raw.size()) {
            std::fclose(fp);
            return false;
        }
        std::fclose(fp);

        if (std::memcmp(raw.data(), "RIFF", 4) != 0 || std::memcmp(raw.data() + 8, "WAVE", 4) != 0)
            return false;

        uint16_t audioFmt = 0, numCh = 0, bitsPerSample = 0;
        uint32_t sampleRate = 0;
        const uint8_t* dataPtr = nullptr;
        uint32_t dataBytes = 0;

        size_t pos = 12;
        while (pos + 8 <= raw.size()) {
            const uint8_t* cid = raw.data() + pos;
            uint32_t csz = 0;
            std::memcpy(&csz, raw.data() + pos + 4, 4);
            pos += 8;
            if (pos + csz > raw.size()) break;
            if (std::memcmp(cid, "fmt ", 4) == 0 && csz >= 16) {
                std::memcpy(&audioFmt, raw.data() + pos + 0, 2);
                std::memcpy(&numCh, raw.data() + pos + 2, 2);
                std::memcpy(&sampleRate, raw.data() + pos + 4, 4);
                std::memcpy(&bitsPerSample, raw.data() + pos + 14, 2);
            } else if (std::memcmp(cid, "data", 4) == 0) {
                dataPtr = raw.data() + pos;
                dataBytes = csz;
            }
            pos += csz + (csz & 1u);
        }

        if (!dataPtr || dataBytes == 0 || (numCh != 1 && numCh != 2)) return false;

        std::vector<float> fltL, fltR;
        if (audioFmt == 1 && bitsPerSample == 16) {
            size_t frames = dataBytes / (2u * numCh);
            fltL.resize(frames);
            fltR.resize(frames);
            const auto* s16 = reinterpret_cast<const int16_t*>(dataPtr);
            for (size_t i = 0; i < frames; ++i) {
                if (numCh == 2) {
                    fltL[i] = s16[i * 2] / 32768.0f;
                    fltR[i] = s16[i * 2 + 1] / 32768.0f;
                } else {
                    fltL[i] = fltR[i] = s16[i] / 32768.0f;
                }
            }
        } else if (audioFmt == 3 && bitsPerSample == 32) {
            size_t frames = dataBytes / (4u * numCh);
            fltL.resize(frames);
            fltR.resize(frames);
            const auto* f32 = reinterpret_cast<const float*>(dataPtr);
            for (size_t i = 0; i < frames; ++i) {
                if (numCh == 2) {
                    fltL[i] = f32[i * 2];
                    fltR[i] = f32[i * 2 + 1];
                } else {
                    fltL[i] = fltR[i] = f32[i];
                }
            }
        } else {
            return false;
        }

        if (fltL.empty() || sampleRate < 4000) return false;

        size_t inFrames = fltL.size();
        size_t outFrames = (sampleRate == 44100)
            ? inFrames
            : static_cast<size_t>(std::max<double>(1.0, std::round(double(inFrames) * 44100.0 / double(sampleRate))));

        auto sharedBuf = std::make_shared<std::vector<int16_t>>(outFrames * 2);
        auto& dst = *sharedBuf;
        for (size_t i = 0; i < outFrames; ++i) {
            double srcPos = (sampleRate == 44100) ? double(i) : (double(i) * double(sampleRate) / 44100.0);
            size_t idx0 = std::min(static_cast<size_t>(srcPos), inFrames - 1);
            size_t idx1 = std::min(idx0 + 1, inFrames - 1);
            float frac = static_cast<float>(srcPos - double(idx0));
            float l = fltL[idx0] + (fltL[idx1] - fltL[idx0]) * frac;
            float r = fltR[idx0] + (fltR[idx1] - fltR[idx0]) * frac;
            int il = static_cast<int>(std::round(std::max(-1.0f, std::min(1.0f, l)) * 32767.0f));
            int ir = static_cast<int>(std::round(std::max(-1.0f, std::min(1.0f, r)) * 32767.0f));
            dst[i * 2 + 0] = static_cast<int16_t>(il);
            dst[i * 2 + 1] = static_cast<int16_t>(ir);
        }

        outClip.pcmStereo = dst;
        outClip.sharedPcm = std::move(sharedBuf);
        outClip.fmt.wFormatTag      = WAVE_FORMAT_PCM;
        outClip.fmt.nChannels       = 2;
        outClip.fmt.nSamplesPerSec  = 44100;
        outClip.fmt.wBitsPerSample  = 16;
        outClip.fmt.nBlockAlign     = 4;
        outClip.fmt.nAvgBytesPerSec = 44100 * 4;
        return true;
    }

    // Play a clip with volume (0..2.0) and pitch (0.45..2.20) on the next free (or oldest) voice.
    int Play(const SoundClip& clip, float volume = 1.0f, float pitch = 1.0f, int tag = 0) {
        PlayOptions opt;
        opt.volume = volume;
        opt.pitch  = pitch;
        opt.tag    = tag;
        return PlayEx(clip, opt);
    }

    // Extended play entry point: adds looping, smooth fade-in and 3D spatialization.
    // Returns the voice index, or -1 when the mixer is not initialized or the clip is empty.
    int PlayEx(const SoundClip& clip, const PlayOptions& opt) {
        if (!inited_ || opt.volume <= 0.001f) return -1;

        std::shared_ptr<const std::vector<int16_t>> pcm = clip.sharedPcm;
        if (!pcm) {
            if (clip.pcmStereo.size() < 2) return -1;
            pcm = std::make_shared<std::vector<int16_t>>(clip.pcmStereo);
        }
        const size_t totalFrames = pcm->size() / 2;
        if (totalFrames == 0) return -1;

        float pitch  = std::max(0.45f, std::min(2.20f, opt.pitch));
        float volume = std::max(0.0f,  std::min(2.0f,  opt.volume));

        EnterCriticalSection(&cs_);

        // Anti-clipping safety net: never stack the very same source WAV on top of
        // itself within the same / adjacent frame window (same-phase superposition
        // -> audible crackle). When it happens, skip this trigger entirely.
        {
            const int16_t* srcData = pcm->data();
            for (size_t i = 0; i < voices_.size(); ++i) {
                const ActiveVoice& v = voices_[i];
                if (!v.active || !v.pcm) continue;
                if (v.pcm->data() != srcData) continue;
                if (v.srcFrame < 900.0) { // ~20ms @ 44.1kHz: still inside the attack transient
                    LeaveCriticalSection(&cs_);
                    return -1;
                }
            }
        }

        int chosen = -1;
        ULONGLONG oldestTick = ~0ULL;
        int oldestIdx = 0;

        for (size_t i = 0; i < voices_.size(); ++i) {
            auto& v = voices_[i];
            if (!v.active) {
                chosen = static_cast<int>(i);
                break;
            }
            if (v.startTick < oldestTick) {
                oldestTick = v.startTick;
                oldestIdx = static_cast<int>(i);
            }
        }
        if (chosen < 0 && !voices_.empty()) chosen = oldestIdx;

        if (chosen >= 0) {
            auto& v = voices_[static_cast<size_t>(chosen)];
            v.pcm         = std::move(pcm);
            v.srcFrame    = 0.0;
            v.totalFrames = totalFrames;
            v.volume      = volume;
            v.pitch       = pitch;
            v.tag         = opt.tag;
            v.startTick   = GetTickCount64();
            v.fadeOutLeft = 0;
            v.fadeOutInit = 0;
            v.active      = true;

            // extended features
            v.loop          = opt.loop;
            v.fadeInSec     = std::max(0.0f, opt.fadeInSec);
            v.fadeInInit    = 0;
            v.fadeInLeft    = 0;
            v.fadeInPending = (v.fadeInSec > 0.0f);
            v.fadeOutSec    = 0.0f;
            v.fadeOutPending = false;
            v.fadeOutSmooth = false;
            v.spatial3D     = opt.spatial3D;
            v.worldPos[0]   = opt.worldPos[0];
            v.worldPos[1]   = opt.worldPos[1];
            v.worldPos[2]   = opt.worldPos[2];
            v.refDist       = (opt.refDist > 0.01f) ? opt.refDist : 6.0f;
            v.maxDist       = (opt.maxDist > v.refDist) ? opt.maxDist : (v.refDist + 1.0f);
        }
        LeaveCriticalSection(&cs_);
        return chosen;
    }

    // Thread-safe listener update (may be called from the game thread every frame).
    // Six floats are stored atomically; a seqlock guarantees the mixer thread always
    // observes a consistent (camera position, camera right axis) pair.
    void SetListener(float camX, float camY, float camZ, float rightX, float rightY, float rightZ) {
        listenerSeq_.fetch_add(1u, std::memory_order_acq_rel);   // odd -> write in progress
        std::atomic_thread_fence(std::memory_order_release);
        lisCamX_.store(camX,     std::memory_order_relaxed);
        lisCamY_.store(camY,     std::memory_order_relaxed);
        lisCamZ_.store(camZ,     std::memory_order_relaxed);
        lisRightX_.store(rightX, std::memory_order_relaxed);
        lisRightY_.store(rightY, std::memory_order_relaxed);
        lisRightZ_.store(rightZ, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);
        listenerSeq_.fetch_add(1u, std::memory_order_acq_rel);   // even -> write done
    }

    void StopByTag(int tag) {
        if (!inited_ || tag == 0) return;
        EnterCriticalSection(&cs_);
        for (auto& v : voices_) {
            if (v.active && v.tag == tag && v.fadeOutLeft == 0) {
                // ~2.5 ms ramp-down avoids hard-cut click while stopping immediately
                v.fadeOutInit = 112;
                v.fadeOutLeft = 112;
            }
        }
        LeaveCriticalSection(&cs_);
    }

    // Smoothly fade out every active voice carrying `tag` over `fadeOutSec` seconds.
    // The voice is released once the ramp reaches zero (no abrupt truncation).
    void StopByTagFade(int tag, float fadeOutSec) {
        if (!inited_ || tag == 0) return;
        const float sec = std::max(0.001f, fadeOutSec);
        EnterCriticalSection(&cs_);
        for (auto& v : voices_) {
            if (v.active && v.tag == tag && v.fadeOutLeft == 0 && !v.fadeOutPending) {
                // resolved into device-frame counters inside the mix loop (device rate is known there)
                v.fadeOutSec     = sec;
                v.fadeOutPending = true;
                v.fadeOutSmooth  = true;
            }
        }
        LeaveCriticalSection(&cs_);
    }

    // Live-update the world position of every active voice carrying `tag` (3D sources).
    void UpdateVoicePosByTag(int tag, float wx, float wy, float wz) {
        if (!inited_ || tag == 0) return;
        EnterCriticalSection(&cs_);
        for (auto& v : voices_) {
            if (v.active && v.tag == tag) {
                v.worldPos[0] = wx;
                v.worldPos[1] = wy;
                v.worldPos[2] = wz;
            }
        }
        LeaveCriticalSection(&cs_);
    }

    // Exposed static helper so external tests can also verify host-PID endpoint matching
    static bool FindActiveEndpointForPid(
        IMMDeviceEnumerator* enumerator,
        DWORD targetPid,
        const std::wstring& excludeDeviceId,
        const std::wstring& globalDefaultId,
        std::wstring& outDeviceId,
        std::string& outFriendlyName) {
        outDeviceId.clear();
        outFriendlyName.clear();
        if (!enumerator || targetPid == 0) return false;

        IMMDeviceCollection* col = nullptr;
        if (FAILED(enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &col)) || !col) {
            return false;
        }

        UINT count = 0;
        col->GetCount(&count);

        std::wstring fallbackDefaultMatchId;
        std::string  fallbackDefaultMatchName;

        for (UINT i = 0; i < count; ++i) {
            IMMDevice* dev = nullptr;
            if (FAILED(col->Item(i, &dev)) || !dev) continue;

            LPWSTR idW = nullptr;
            std::wstring devId;
            if (SUCCEEDED(dev->GetId(&idW)) && idW) {
                devId = idW;
                CoTaskMemFree(idW);
            }

            if (devId.empty() || (!excludeDeviceId.empty() && devId == excludeDeviceId)) {
                dev->Release();
                continue;
            }

            bool hasActiveTargetSession = false;
            IAudioSessionManager2* sm2 = nullptr;
            if (SUCCEEDED(dev->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr,
                                        reinterpret_cast<void**>(&sm2))) && sm2) {
                IAudioSessionEnumerator* se = nullptr;
                if (SUCCEEDED(sm2->GetSessionEnumerator(&se)) && se) {
                    int sc = 0;
                    se->GetCount(&sc);
                    for (int j = 0; j < sc; ++j) {
                        IAudioSessionControl* sc1 = nullptr;
                        if (SUCCEEDED(se->GetSession(j, &sc1)) && sc1) {
                            AudioSessionState st = AudioSessionStateInactive;
                            if (SUCCEEDED(sc1->GetState(&st)) && st == AudioSessionStateActive) {
                                IAudioSessionControl2* sc2 = nullptr;
                                if (SUCCEEDED(sc1->QueryInterface(__uuidof(IAudioSessionControl2),
                                                                  reinterpret_cast<void**>(&sc2))) && sc2) {
                                    DWORD pid = 0;
                                    if (SUCCEEDED(sc2->GetProcessId(&pid)) && pid == targetPid) {
                                        hasActiveTargetSession = true;
                                    }
                                    sc2->Release();
                                }
                            }
                            sc1->Release();
                        }
                        if (hasActiveTargetSession) break;
                    }
                    se->Release();
                }
                sm2->Release();
            }

            if (hasActiveTargetSession) {
                std::string friendly = ReadDeviceFriendlyName(dev);
                // Prefer non-global-default endpoint first (e.g. per-app routed CABLE-B while Speakers is global default)
                if (!globalDefaultId.empty() && devId == globalDefaultId) {
                    if (fallbackDefaultMatchId.empty()) {
                        fallbackDefaultMatchId   = devId;
                        fallbackDefaultMatchName = friendly;
                    }
                } else {
                    outDeviceId     = std::move(devId);
                    outFriendlyName = std::move(friendly);
                    dev->Release();
                    col->Release();
                    return true;
                }
            }
            dev->Release();
        }
        col->Release();

        if (!fallbackDefaultMatchId.empty()) {
            outDeviceId     = std::move(fallbackDefaultMatchId);
            outFriendlyName = std::move(fallbackDefaultMatchName);
            return true;
        }
        return false;
    }

private:
    enum class OutputSampleFmt {
        Float32,
        Int16,
        Int24Packed,
        Int32
    };

    struct OutputSpec {
        uint32_t sampleRate = 48000;
        uint16_t channels   = 2;
        OutputSampleFmt fmt = OutputSampleFmt::Float32;
        bool useEventDriven = false;
    };

    // Listener pose used by the 3D spatialization stage.
    struct ListenerState {
        float camX = 0.0f, camY = 0.0f, camZ = 0.0f;
        float rightX = 1.0f, rightY = 0.0f, rightZ = 0.0f;
    };

    // Lock-free snapshot of the listener: the six floats are stored atomically and the
    // seqlock counter guarantees position + right axis always belong to the same update.
    ListenerState GetListenerSnapshot() const {
        ListenerState s{};
        for (int attempt = 0; attempt < 8; ++attempt) {
            const uint32_t s0 = listenerSeq_.load(std::memory_order_acquire);
            if (s0 & 1u) continue;                            // writer in progress -> retry
            s.camX   = lisCamX_.load(std::memory_order_relaxed);
            s.camY   = lisCamY_.load(std::memory_order_relaxed);
            s.camZ   = lisCamZ_.load(std::memory_order_relaxed);
            s.rightX = lisRightX_.load(std::memory_order_relaxed);
            s.rightY = lisRightY_.load(std::memory_order_relaxed);
            s.rightZ = lisRightZ_.load(std::memory_order_relaxed);
            std::atomic_thread_fence(std::memory_order_acquire);
            const uint32_t s1 = listenerSeq_.load(std::memory_order_acquire);
            if (s0 == s1) return s;                           // consistent snapshot
        }
        return s;
    }

    struct ActiveVoice {
        std::shared_ptr<const std::vector<int16_t>> pcm;
        double    srcFrame    = 0.0;
        size_t    totalFrames = 0;
        float     volume      = 1.0f;
        float     pitch       = 1.0f;
        ULONGLONG startTick   = 0;
        int       tag         = 0;
        int       fadeOutInit = 0;
        int       fadeOutLeft = 0;
        bool      active      = false;
        // --- extended features: loop / fades / 3D spatialization ---
        bool      loop          = false;
        int       fadeInInit    = 0;
        int       fadeInLeft    = 0;
        float     fadeInSec     = 0.0f;
        bool      fadeInPending = false;
        float     fadeOutSec    = 0.0f;
        bool      fadeOutPending = false;
        bool      fadeOutSmooth = false;
        bool      spatial3D     = false;
        float     worldPos[3]   = { 0.0f, 0.0f, 0.0f };
        float     refDist       = 6.0f;
        float     maxDist       = 28.0f;
    };

    void CleanupEvents() {
        if (stopEvent_)  { CloseHandle(stopEvent_);  stopEvent_  = nullptr; }
        if (readyEvent_) { CloseHandle(readyEvent_); readyEvent_ = nullptr; }
    }

    void EmitLog(const char* msg) {
        if (auto cb = logCb_.load(std::memory_order_acquire)) {
            cb(msg);
        }
    }

    static std::string ReadDeviceFriendlyName(IMMDevice* dev) {
        if (!dev) return "(null)";
        IPropertyStore* ps = nullptr;
        PROPVARIANT pv;
        PropVariantInit(&pv);
        std::string result = "(unknown)";
        if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &ps)) && ps) {
            if (SUCCEEDED(ps->GetValue(yamato_wasapi_detail::kPkeyDeviceFriendlyName, &pv)) &&
                pv.vt == VT_LPWSTR && pv.pwszVal) {
                char buf[256] = {};
                int n = WideCharToMultiByte(CP_UTF8, 0, pv.pwszVal, -1, buf, sizeof(buf) - 1, nullptr, nullptr);
                if (n > 0) result = buf;
            }
            ps->Release();
        }
        PropVariantClear(&pv);
        return result;
    }

    static std::wstring GetGlobalDefaultRenderId(IMMDeviceEnumerator* enumerator) {
        if (!enumerator) return {};
        IMMDevice* def = nullptr;
        std::wstring res;
        if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &def)) && def) {
            LPWSTR idW = nullptr;
            if (SUCCEEDED(def->GetId(&idW)) && idW) {
                res = idW;
                CoTaskMemFree(idW);
            }
            def->Release();
        }
        return res;
    }

    static bool ParseMixFormat(const WAVEFORMATEX* wfx, OutputSpec& out) {
        if (!wfx || wfx->nSamplesPerSec < 8000 || wfx->nChannels == 0) return false;
        out.sampleRate = wfx->nSamplesPerSec;
        out.channels   = wfx->nChannels;

        if (wfx->wFormatTag == WAVE_FORMAT_IEEE_FLOAT && wfx->wBitsPerSample == 32) {
            out.fmt = OutputSampleFmt::Float32;
            return true;
        }
        if (wfx->wFormatTag == WAVE_FORMAT_PCM) {
            if (wfx->wBitsPerSample == 16) { out.fmt = OutputSampleFmt::Int16;       return true; }
            if (wfx->wBitsPerSample == 24) { out.fmt = OutputSampleFmt::Int24Packed; return true; }
            if (wfx->wBitsPerSample == 32) { out.fmt = OutputSampleFmt::Int32;       return true; }
            return false;
        }
        if (wfx->wFormatTag == WAVE_FORMAT_EXTENSIBLE && wfx->cbSize >= 22) {
            const auto* ext = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(wfx);
            if (IsEqualGUID(ext->SubFormat, yamato_wasapi_detail::kSubFormatIeeeFloat) &&
                wfx->wBitsPerSample == 32) {
                out.fmt = OutputSampleFmt::Float32;
                return true;
            }
            if (IsEqualGUID(ext->SubFormat, yamato_wasapi_detail::kSubFormatPcm)) {
                if (wfx->wBitsPerSample == 16) { out.fmt = OutputSampleFmt::Int16;       return true; }
                if (wfx->wBitsPerSample == 24) { out.fmt = OutputSampleFmt::Int24Packed; return true; }
                if (wfx->wBitsPerSample == 32) { out.fmt = OutputSampleFmt::Int32;       return true; }
            }
        }
        return false;
    }

    static const char* FmtTag(OutputSampleFmt f) {
        switch (f) {
            case OutputSampleFmt::Float32:     return "f32";
            case OutputSampleFmt::Int16:       return "s16";
            case OutputSampleFmt::Int24Packed: return "s24";
            case OutputSampleFmt::Int32:       return "s32";
        }
        return "?";
    }

    static inline float SoftLimit(float x) {
        constexpr float kKnee = 0.85f;
        float ax = std::fabs(x);
        if (ax <= kKnee) return x;
        float over = (ax - kKnee) / (1.0f - kKnee);
        float limited = kKnee + (1.0f - kKnee) * std::tanh(over);
        return (x >= 0.0f) ? limited : -limited;
    }

    bool MixFramesIntoBuffer(BYTE* dst, UINT32 numFrames, const OutputSpec& spec) {
        if (!dst || numFrames == 0) return false;
        const double invDevRate = 44100.0 / double(spec.sampleRate);
        const double devRate     = double(spec.sampleRate);

        mixL_.assign(numFrames, 0.0f);
        mixR_.assign(numFrames, 0.0f);

        bool anyAudio = false;
        const ListenerState listener = GetListenerSnapshot();
        EnterCriticalSection(&cs_);
        for (auto& v : voices_) {
            if (!v.active || !v.pcm || v.totalFrames == 0) continue;
            const int16_t* samples = v.pcm->data();
            const size_t maxIdx = v.totalFrames - 1;
            const double step = double(v.pitch) * invDevRate;

            // Resolve duration based fades into device-frame counters (device rate is known here).
            if (v.fadeOutPending) {
                v.fadeOutInit    = std::max(1, static_cast<int>(std::lround(double(v.fadeOutSec) * devRate)));
                v.fadeOutLeft    = v.fadeOutInit;
                v.fadeOutPending = false;
                v.fadeOutSmooth  = true;
            }
            if (v.fadeInPending) {
                v.fadeInInit    = std::max(1, static_cast<int>(std::lround(double(v.fadeInSec) * devRate)));
                v.fadeInLeft    = v.fadeInInit;
                v.fadeInPending = false;
            }

            // 3D spatialization: distance attenuation + horizontal pan against the live listener.
            float spatialGain = 1.0f;
            float panL = 1.0f;
            float panR = 1.0f;
            if (v.spatial3D) {
                const float dx = v.worldPos[0] - listener.camX;
                const float dy = v.worldPos[1] - listener.camY;
                const float dz = v.worldPos[2] - listener.camZ;
                const float d  = std::sqrt(dx * dx + dy * dy + dz * dz);
                const float maxDist = (v.maxDist > 0.0f) ? v.maxDist : 1.0f;
                const float refDist  = (v.refDist  > 0.0f) ? v.refDist  : 1.0f;
                if (d >= maxDist) {
                    spatialGain = 0.0f;                  // fully out of range
                } else {
                    const float x = d / refDist;
                    float distGain = 1.0f / (1.0f + x * x);
                    // smooth roll-off over the last quarter of the range so it never hard cuts
                    const float edge = std::max(1.0f, maxDist * 0.25f);
                    const float t = std::max(0.0f, std::min(1.0f, (maxDist - d) / edge));
                    distGain *= t * t * (3.0f - 2.0f * t);
                    spatialGain = distGain;

                    float pan = 0.0f;
                    if (d > 1e-4f) {
                        float rx = listener.rightX, ry = listener.rightY, rz = listener.rightZ;
                        const float rl = std::sqrt(rx * rx + ry * ry + rz * rz);
                        if (rl > 1e-6f) { rx /= rl; ry /= rl; rz /= rl; }
                        pan = (dx * rx + dy * ry + dz * rz) / d;
                        pan = std::max(-1.0f, std::min(1.0f, pan));
                    }
                    // mild equal-power pan: at least ~35% cross-feed, never a single dead ear
                    constexpr float kPanWidth = 0.65f;
                    panL = std::sqrt(0.5f * (1.0f - kPanWidth * pan));
                    panR = std::sqrt(0.5f * (1.0f + kPanWidth * pan));
                }
            }
            const float gain = v.volume * (1.0f / 32768.0f) * spatialGain;

            for (UINT32 f = 0; f < numFrames; ++f) {
                if (v.srcFrame >= double(v.totalFrames)) {
                    if (!v.loop) {
                        v.active = false;
                        v.pcm.reset();
                        break;
                    }
                    // seamless loop wrap-around: rewind into the clip, never read out of bounds
                    v.srcFrame -= double(v.totalFrames);
                    if (v.srcFrame < 0.0 || v.srcFrame >= double(v.totalFrames))
                        v.srcFrame = std::fmod(v.srcFrame, double(v.totalFrames));
                    if (v.srcFrame < 0.0) v.srcFrame = 0.0;
                }
                size_t i0 = static_cast<size_t>(v.srcFrame);
                if (i0 > maxIdx) i0 = maxIdx;                       // boundary safe interpolation
                size_t i1 = (i0 < maxIdx) ? (i0 + 1) : maxIdx;
                float frac = static_cast<float>(v.srcFrame - double(i0));

                float sL = float(samples[i0 * 2 + 0]) * (1.0f - frac) + float(samples[i1 * 2 + 0]) * frac;
                float sR = float(samples[i0 * 2 + 1]) * (1.0f - frac) + float(samples[i1 * 2 + 1]) * frac;

                float env = gain;
                if (v.fadeInInit > 0 && v.fadeInLeft > 0) {
                    --v.fadeInLeft;
                    const float t = 1.0f - float(v.fadeInLeft) / float(v.fadeInInit);
                    env *= 0.5f * (1.0f - std::cos(3.14159265358979f * t));   // smooth fade-in
                }
                if (v.fadeOutLeft > 0) {
                    const float rem = float(v.fadeOutLeft) / float(std::max(1, v.fadeOutInit));
                    const float shape = v.fadeOutSmooth
                        ? (0.5f * (1.0f + std::cos(3.14159265358979f * (1.0f - rem))))
                        : rem;
                    env *= shape;
                    --v.fadeOutLeft;
                    if (v.fadeOutLeft == 0) {
                        mixL_[f] += sL * env * panL;
                        mixR_[f] += sR * env * panR;
                        anyAudio = true;
                        v.active = false;
                        v.pcm.reset();
                        break;
                    }
                }

                mixL_[f] += sL * env * panL;
                mixR_[f] += sR * env * panR;
                if (env != 0.0f) anyAudio = true;
                v.srcFrame += step;
            }
        }
        LeaveCriticalSection(&cs_);

        if (!anyAudio) return false;

        const uint16_t ch = spec.channels;
        switch (spec.fmt) {
            case OutputSampleFmt::Float32: {
                auto* out = reinterpret_cast<float*>(dst);
                for (UINT32 f = 0; f < numFrames; ++f) {
                    float l = SoftLimit(mixL_[f]);
                    float r = SoftLimit(mixR_[f]);
                    float* frame = out + size_t(f) * ch;
                    if (ch == 1) {
                        frame[0] = 0.5f * (l + r);
                    } else {
                        frame[0] = l;
                        frame[1] = r;
                        for (uint16_t c = 2; c < ch; ++c) frame[c] = 0.0f;
                    }
                }
                break;
            }
            case OutputSampleFmt::Int16: {
                auto* out = reinterpret_cast<int16_t*>(dst);
                for (UINT32 f = 0; f < numFrames; ++f) {
                    float l = SoftLimit(mixL_[f]);
                    float r = SoftLimit(mixR_[f]);
                    int16_t* frame = out + size_t(f) * ch;
                    if (ch == 1) {
                        frame[0] = static_cast<int16_t>(std::lround(0.5f * (l + r) * 32767.0f));
                    } else {
                        frame[0] = static_cast<int16_t>(std::lround(l * 32767.0f));
                        frame[1] = static_cast<int16_t>(std::lround(r * 32767.0f));
                        for (uint16_t c = 2; c < ch; ++c) frame[c] = 0;
                    }
                }
                break;
            }
            case OutputSampleFmt::Int24Packed: {
                for (UINT32 f = 0; f < numFrames; ++f) {
                    float l = SoftLimit(mixL_[f]);
                    float r = SoftLimit(mixR_[f]);
                    BYTE* frame = dst + size_t(f) * ch * 3u;
                    auto write24 = [](BYTE* p, float s) {
                        int32_t v = static_cast<int32_t>(std::lround(s * 8388607.0f));
                        if (v >  8388607) v =  8388607;
                        if (v < -8388608) v = -8388608;
                        p[0] = static_cast<BYTE>(v & 0xFF);
                        p[1] = static_cast<BYTE>((v >> 8) & 0xFF);
                        p[2] = static_cast<BYTE>((v >> 16) & 0xFF);
                    };
                    if (ch == 1) {
                        write24(frame, 0.5f * (l + r));
                    } else {
                        write24(frame + 0, l);
                        write24(frame + 3, r);
                        if (ch > 2) std::memset(frame + 6, 0, size_t(ch - 2) * 3u);
                    }
                }
                break;
            }
            case OutputSampleFmt::Int32: {
                auto* out = reinterpret_cast<int32_t*>(dst);
                for (UINT32 f = 0; f < numFrames; ++f) {
                    float l = SoftLimit(mixL_[f]);
                    float r = SoftLimit(mixR_[f]);
                    int32_t* frame = out + size_t(f) * ch;
                    auto toS32 = [](float s) -> int32_t {
                        double d = double(s) * 2147483647.0;
                        if (d >  2147483647.0) d =  2147483647.0;
                        if (d < -2147483648.0) d = -2147483648.0;
                        return static_cast<int32_t>(d);
                    };
                    if (ch == 1) {
                        frame[0] = toS32(0.5f * (l + r));
                    } else {
                        frame[0] = toS32(l);
                        frame[1] = toS32(r);
                        for (uint16_t c = 2; c < ch; ++c) frame[c] = 0;
                    }
                }
                break;
            }
        }
        return true;
    }

    static DWORD WINAPI MixerThreadEntry(LPVOID param) {
        if (auto* self = static_cast<PolyAudioPool*>(param)) {
            self->MixerThreadLoop();
        }
        return 0;
    }

    void MixerThreadLoop() {
        HRESULT coHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        const bool coInited = SUCCEEDED(coHr);
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);

        IMMDeviceEnumerator* enumerator = nullptr;
        yamato_wasapi_detail::DefaultDeviceNotif* notif = nullptr;
        if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                       __uuidof(IMMDeviceEnumerator),
                                       reinterpret_cast<void**>(&enumerator))) && enumerator) {
            notif = new yamato_wasapi_detail::DefaultDeviceNotif(&defaultChanged_);
            if (FAILED(enumerator->RegisterEndpointNotificationCallback(notif))) {
                notif->Release();
                notif = nullptr;
            }
        }

        HANDLE sampleEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        bool signaledReady = false;
        bool allowEventDriven = true;
        const DWORD selfPid = GetCurrentProcessId();

        std::wstring pendingTargetId;
        std::string  pendingTargetName;
        bool         pendingFromMirror = false;

        while (!stopRequested_.load(std::memory_order_acquire)) {
            defaultChanged_.store(false, std::memory_order_release);

            if (!enumerator) {
                std::snprintf(backendStatus_, sizeof(backendStatus_), "WASAPI(no-enumerator)");
                if (!signaledReady && readyEvent_) { SetEvent(readyEvent_); signaledReady = true; }
                WaitForSingleObject(stopEvent_, 500);
                continue;
            }

            // 1. Choose target IMMDevice:
            //    a) Pending switch detected by live mirror scan, OR
            //    b) Active session belonging to our own process (FMOD game audio, e.g. CABLE-B Input), OR
            //    c) Standard default render endpoint (eConsole -> eMultimedia) until FMOD creates its session.
            IMMDevice* device = nullptr;
            std::wstring boundId;
            std::string  boundName;
            bool boundByMirror = false;

            if (!pendingTargetId.empty()) {
                if (SUCCEEDED(enumerator->GetDevice(pendingTargetId.c_str(), &device)) && device) {
                    boundId       = pendingTargetId;
                    boundName     = pendingTargetName.empty() ? ReadDeviceFriendlyName(device) : pendingTargetName;
                    boundByMirror = pendingFromMirror;
                }
                pendingTargetId.clear();
                pendingTargetName.clear();
                pendingFromMirror = false;
            }

            if (!device) {
                std::wstring globalDefId = GetGlobalDefaultRenderId(enumerator);
                std::wstring mirroredId;
                std::string  mirroredName;
                if (FindActiveEndpointForPid(enumerator, selfPid, L"", globalDefId, mirroredId, mirroredName) &&
                    SUCCEEDED(enumerator->GetDevice(mirroredId.c_str(), &device)) && device) {
                    boundId       = std::move(mirroredId);
                    boundName     = std::move(mirroredName);
                    boundByMirror = true;
                }
            }

            if (!device) {
                if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device)) && device) {
                    LPWSTR idW = nullptr;
                    if (SUCCEEDED(device->GetId(&idW)) && idW) {
                        boundId = idW;
                        CoTaskMemFree(idW);
                    }
                    boundName     = ReadDeviceFriendlyName(device);
                    boundByMirror = false;
                }
            }

            if (!device) {
                std::snprintf(backendStatus_, sizeof(backendStatus_), "WASAPI(no-device,retrying)");
                if (!signaledReady && readyEvent_) { SetEvent(readyEvent_); signaledReady = true; }
                WaitForSingleObject(stopEvent_, 500);
                continue;
            }

            IAudioClient* client = nullptr;
            HRESULT actHr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                                             reinterpret_cast<void**>(&client));
            device->Release();
            device = nullptr;

            if (FAILED(actHr) || !client) {
                std::snprintf(backendStatus_, sizeof(backendStatus_), "WASAPI(activate-fail:0x%08lX)",
                              static_cast<unsigned long>(actHr));
                if (!signaledReady && readyEvent_) { SetEvent(readyEvent_); signaledReady = true; }
                WaitForSingleObject(stopEvent_, 250);
                continue;
            }

            WAVEFORMATEX* mixFmt = nullptr;
            OutputSpec spec{};
            bool initOk = false;
            bool triedInit = false;
            constexpr REFERENCE_TIME kBufDur100ns = 40 * 10000; // 40 ms shared buffer

            if (SUCCEEDED(client->GetMixFormat(&mixFmt)) && mixFmt && ParseMixFormat(mixFmt, spec)) {
                triedInit = true;
                if (allowEventDriven && sampleEvent) {
                    HRESULT hr = client->Initialize(
                        AUDCLNT_SHAREMODE_SHARED,
                        yamato_wasapi_detail::kStreamFlagEventCallback,
                        kBufDur100ns, 0, mixFmt, nullptr);
                    if (SUCCEEDED(hr)) {
                        if (SUCCEEDED(client->SetEventHandle(sampleEvent))) {
                            spec.useEventDriven = true;
                            initOk = true;
                        } else {
                            allowEventDriven = false;
                        }
                    } else {
                        allowEventDriven = false;
                    }
                } else {
                    HRESULT hr = client->Initialize(
                        AUDCLNT_SHAREMODE_SHARED, 0, kBufDur100ns, 0, mixFmt, nullptr);
                    if (SUCCEEDED(hr)) {
                        spec.useEventDriven = false;
                        initOk = true;
                    }
                }
            }

            if (!initOk && !triedInit) {
                WAVEFORMATEX fallbackWfx{};
                fallbackWfx.wFormatTag      = WAVE_FORMAT_PCM;
                fallbackWfx.nChannels       = 2;
                fallbackWfx.nSamplesPerSec  = 44100;
                fallbackWfx.wBitsPerSample  = 16;
                fallbackWfx.nBlockAlign     = 4;
                fallbackWfx.nAvgBytesPerSec = 44100 * 4;
                spec.sampleRate     = 44100;
                spec.channels       = 2;
                spec.fmt            = OutputSampleFmt::Int16;
                spec.useEventDriven = false;
                DWORD flags = yamato_wasapi_detail::kStreamFlagAutoConvertPcm |
                              yamato_wasapi_detail::kStreamFlagSrcDefaultQual;
                if (SUCCEEDED(client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, kBufDur100ns, 0, &fallbackWfx, nullptr))) {
                    initOk = true;
                }
            }

            if (mixFmt) {
                CoTaskMemFree(mixFmt);
                mixFmt = nullptr;
            }

            UINT32 bufFrames = 0;
            IAudioRenderClient* render = nullptr;
            if (initOk &&
                SUCCEEDED(client->GetBufferSize(&bufFrames)) && bufFrames > 0 &&
                SUCCEEDED(client->GetService(__uuidof(IAudioRenderClient), reinterpret_cast<void**>(&render))) &&
                render) {

                BYTE* primeBuf = nullptr;
                if (SUCCEEDED(render->GetBuffer(bufFrames, &primeBuf))) {
                    render->ReleaseBuffer(bufFrames, AUDCLNT_BUFFERFLAGS_SILENT);
                }

                if (SUCCEEDED(client->Start())) {
                    std::snprintf(backendStatus_, sizeof(backendStatus_),
                                  "WASAPI(%s: %s) %uHz %uch %s %s",
                                  boundByMirror ? "HostMirror" : "Default",
                                  boundName.c_str(),
                                  spec.sampleRate,
                                  static_cast<unsigned>(spec.channels),
                                  FmtTag(spec.fmt),
                                  spec.useEventDriven ? "ev" : "poll");
                    if (signaledReady) {
                        char logBuf[320] = {};
                        std::snprintf(logBuf, sizeof(logBuf), "PolyAudioPool routed -> [%s]", backendStatus_);
                        EmitLog(logBuf);
                    } else if (readyEvent_) {
                        SetEvent(readyEvent_);
                        signaledReady = true;
                    }

                    ULONGLONG lastMirrorScanMs = GetTickCount64();
                    int globalDefaultSwitchStreak = 0;
                    HANDLE waitHandles[2] = {stopEvent_, sampleEvent};

                    while (!stopRequested_.load(std::memory_order_acquire)) {
                        if (spec.useEventDriven) {
                            DWORD w = WaitForMultipleObjects(2, waitHandles, FALSE, 50);
                            if (w == WAIT_OBJECT_0) break;
                        } else {
                            if (WaitForSingleObject(stopEvent_, 8) == WAIT_OBJECT_0) break;
                        }

                        UINT32 padding = 0;
                        HRESULT hr = client->GetCurrentPadding(&padding);
                        if (FAILED(hr)) break; // AUDCLNT_E_DEVICE_INVALIDATED -> reconnect

                        if (padding < bufFrames) {
                            UINT32 avail = bufFrames - padding;
                            BYTE* outBuf = nullptr;
                            hr = render->GetBuffer(avail, &outBuf);
                            if (FAILED(hr)) break;

                            bool hasAudio = MixFramesIntoBuffer(outBuf, avail, spec);
                            hr = render->ReleaseBuffer(avail, hasAudio ? 0 : AUDCLNT_BUFFERFLAGS_SILENT);
                            if (FAILED(hr)) break;
                        }

                        // Periodically mirror any OTHER endpoint where host FMOD is actively outputting
                        // (catches both late FMOD startup on CABLE-B and live mid-game device changes!)
                        ULONGLONG nowMs = GetTickCount64();
                        if (nowMs - lastMirrorScanMs >= 800ULL) {
                            lastMirrorScanMs = nowMs;
                            std::wstring otherId;
                            std::string  otherName;
                            std::wstring globalDefId = GetGlobalDefaultRenderId(enumerator);
                            if (FindActiveEndpointForPid(enumerator, selfPid, boundId, globalDefId, otherId, otherName)) {
                                // Switch immediately to any non-default routed device (e.g. CABLE-B).
                                // Require 2 consecutive scans (~1.6s) before leaving a non-default device back to
                                // the global default so transient overlay chimes never pull us off CABLE-B.
                                const bool leavingCustomForDefault =
                                    (!globalDefId.empty() && boundId != globalDefId && otherId == globalDefId);
                                if (!leavingCustomForDefault || ++globalDefaultSwitchStreak >= 2) {
                                    pendingTargetId   = std::move(otherId);
                                    pendingTargetName = std::move(otherName);
                                    pendingFromMirror = true;
                                    break;
                                }
                            } else {
                                globalDefaultSwitchStreak = 0;
                            }
                            if (!boundByMirror && defaultChanged_.exchange(false, std::memory_order_acq_rel)) {
                                break;
                            }
                        }
                    }

                    client->Stop();
                }
            }

            if (render) { render->Release(); render = nullptr; }
            if (client) { client->Release(); client = nullptr; }

            if (!signaledReady && readyEvent_) { SetEvent(readyEvent_); signaledReady = true; }

            if (!stopRequested_.load(std::memory_order_acquire)) {
                // Fast 20ms hop on deliberate mirror switch; 150ms backoff on device error/disconnect
                WaitForSingleObject(stopEvent_, pendingTargetId.empty() ? 150 : 20);
            }
        }

        if (sampleEvent) CloseHandle(sampleEvent);
        if (enumerator) {
            if (notif) {
                enumerator->UnregisterEndpointNotificationCallback(notif);
                notif->Release();
                notif = nullptr;
            }
            enumerator->Release();
            enumerator = nullptr;
        }
        if (coInited) CoUninitialize();
    }

    CRITICAL_SECTION cs_{};
    std::vector<ActiveVoice> voices_;
    std::vector<float> mixL_;
    std::vector<float> mixR_;
    HANDLE thread_     = nullptr;
    HANDLE stopEvent_  = nullptr;
    HANDLE readyEvent_ = nullptr;
    std::atomic<bool> stopRequested_{false};
    std::atomic<bool> defaultChanged_{false};
    std::atomic<LogCallback> logCb_{nullptr};
    // Listener pose: six atomic floats guarded by a seqlock (see SetListener / GetListenerSnapshot).
    std::atomic<uint32_t> listenerSeq_{0};
    std::atomic<float> lisCamX_{0.0f};
    std::atomic<float> lisCamY_{0.0f};
    std::atomic<float> lisCamZ_{0.0f};
    std::atomic<float> lisRightX_{1.0f};
    std::atomic<float> lisRightY_{0.0f};
    std::atomic<float> lisRightZ_{0.0f};
    char backendStatus_[256] = "WASAPI(uninit)";
    bool csInited_ = false;
    bool inited_   = false;
};
