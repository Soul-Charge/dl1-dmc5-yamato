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
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <vector>

// Zero-dependency 16-voice polyphonic WASAPI Shared Mode software mixer (44.1 kHz Stereo source).
//
// Why WASAPI + DEVINTERFACE_AUDIO_RENDER instead of WinMM waveOut(WAVE_MAPPER):
//   1. Windows 10/11 per-app audio routing ("App volume and device preferences" / Volume Mixer,
//      e.g. routing DyingLightGame.exe to CABLE-B while system default stays on Speakers) is
//      honored natively by ActivateAudioInterfaceAsync(DEVINTERFACE_AUDIO_RENDER), whereas
//      legacy WinMM waveOutOpen(WAVE_MAPPER) binds to the global default speaker at startup and
//      ignores per-app device overrides and live mid-game device switches.
//   2. Automatic Stream Routing + AUDCLNT_E_DEVICE_INVALIDATED auto-reconnect lets the user
//      switch output devices on the fly without restarting the game or losing voice playback.
//   3. Fallback chain: DEVINTERFACE_AUDIO_RENDER (Win10+ per-app + auto-routing) ->
//      IMMDeviceEnumerator::GetDefaultAudioEndpoint + IMMNotificationClient (Win7/8) ->
//      silent idle retry if audio service is temporarily unavailable.

namespace yamato_wasapi_detail {

// Official Windows SDK GUIDs (declared locally to avoid MinGW version/initguid issues)
static constexpr GUID kDevInterfaceAudioRender = {
    0xe6327cad, 0xdcec, 0x4949, {0xae, 0x8a, 0x99, 0x1e, 0x97, 0x6a, 0x79, 0xd2}
};
static constexpr GUID kIidIActivateAudioInterfaceCompletionHandler = {
    0x41d949ab, 0x9862, 0x444a, {0x80, 0xf6, 0xc2, 0x61, 0x33, 0x4d, 0xa5, 0xeb}
};
static constexpr GUID kIidIAgileObject = {
    0x94ea2b94, 0xe9cc, 0x49e0, {0xc0, 0xff, 0xee, 0x64, 0xca, 0x8f, 0x5b, 0x90}
};
static constexpr GUID kSubFormatIeeeFloat = {
    0x00000003, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}
};
static constexpr GUID kSubFormatPcm = {
    0x00000001, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}
};

static constexpr DWORD kStreamFlagEventCallback   = 0x00040000u;
static constexpr DWORD kStreamFlagAutoConvertPcm  = 0x80000000u;
static constexpr DWORD kStreamFlagSrcDefaultQual  = 0x08000000u;

struct IYmtActivateAudioInterfaceAsyncOperation : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetActivateResult(
        HRESULT* activateResult,
        IUnknown** activatedInterface) = 0;
};

struct IYmtActivateAudioInterfaceCompletionHandler : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE ActivateCompleted(
        IYmtActivateAudioInterfaceAsyncOperation* activateOperation) = 0;
};

using FnActivateAudioInterfaceAsync = HRESULT (WINAPI*)(
    LPCWSTR deviceInterfacePath,
    REFIID riid,
    PROPVARIANT* activationParams,
    IYmtActivateAudioInterfaceCompletionHandler* completionHandler,
    IYmtActivateAudioInterfaceAsyncOperation** activationOperation);

class ActivateCompletionHandler final : public IYmtActivateAudioInterfaceCompletionHandler {
public:
    explicit ActivateCompletionHandler(HANDLE doneEvent)
        : doneEvent_(doneEvent) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (IsEqualIID(riid, __uuidof(IUnknown)) ||
            IsEqualIID(riid, kIidIActivateAudioInterfaceCompletionHandler) ||
            IsEqualIID(riid, kIidIAgileObject)) {
            *ppv = static_cast<IYmtActivateAudioInterfaceCompletionHandler*>(this);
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
        if (r == 0) {
            if (activatedObj_) {
                activatedObj_->Release();
                activatedObj_ = nullptr;
            }
            delete this;
        }
        return r;
    }

    HRESULT STDMETHODCALLTYPE ActivateCompleted(
        IYmtActivateAudioInterfaceAsyncOperation* op) override {
        HRESULT actHr = E_FAIL;
        IUnknown* unk = nullptr;
        if (op) {
            HRESULT hr = op->GetActivateResult(&actHr, &unk);
            if (FAILED(hr)) {
                actHr = hr;
                if (unk) {
                    unk->Release();
                    unk = nullptr;
                }
            }
        }
        activateHr_ = actHr;
        activatedObj_ = unk; // ownership transferred to handler until TakeClient() or Release()
        completed_.store(true, std::memory_order_release);
        if (doneEvent_) SetEvent(doneEvent_);
        return S_OK;
    }

    bool IsCompleted() const { return completed_.load(std::memory_order_acquire); }
    HRESULT GetActivateHr() const { return activateHr_; }

    IAudioClient* TakeAudioClient() {
        if (!activatedObj_) return nullptr;
        IAudioClient* client = nullptr;
        activatedObj_->QueryInterface(__uuidof(IAudioClient), reinterpret_cast<void**>(&client));
        activatedObj_->Release();
        activatedObj_ = nullptr;
        return client;
    }

private:
    std::atomic<LONG> refCount_{1};
    HANDLE doneEvent_ = nullptr;
    std::atomic<bool> completed_{false};
    HRESULT activateHr_ = E_FAIL;
    IUnknown* activatedObj_ = nullptr;
};

class FallbackDefaultDeviceNotif final : public IMMNotificationClient {
public:
    explicit FallbackDefaultDeviceNotif(std::atomic<bool>* flag) : reconnectFlag_(flag) {}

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
    struct SoundClip {
        std::vector<int16_t> pcmStereo; // interleaved L, R @ 44100 Hz
        std::shared_ptr<const std::vector<int16_t>> sharedPcm;
        WAVEFORMATEX fmt{};
    };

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
        reconnectRequested_.store(false, std::memory_order_release);
        std::snprintf(backendStatus_, sizeof(backendStatus_), "WASAPI(starting)");

        thread_ = CreateThread(nullptr, 0, &PolyAudioPool::MixerThreadEntry, this, 0, nullptr);
        if (!thread_) {
            CleanupEvents();
            DeleteCriticalSection(&cs_);
            csInited_ = false;
            return false;
        }

        // Wait briefly for initial endpoint activation so startup log reflects the live route.
        WaitForSingleObject(readyEvent_, 800);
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

        // Decode to float stereo first, then resample to 44100 Hz int16 stereo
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
        if (!inited_ || volume <= 0.001f) return -1;

        std::shared_ptr<const std::vector<int16_t>> pcm = clip.sharedPcm;
        if (!pcm) {
            if (clip.pcmStereo.size() < 2) return -1;
            pcm = std::make_shared<std::vector<int16_t>>(clip.pcmStereo);
        }
        const size_t totalFrames = pcm->size() / 2;
        if (totalFrames == 0) return -1;

        pitch  = std::max(0.45f, std::min(2.20f, pitch));
        volume = std::max(0.0f,  std::min(2.0f,  volume));

        EnterCriticalSection(&cs_);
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
            v.tag         = tag;
            v.startTick   = GetTickCount64();
            v.fadeOutLeft = 0;
            v.fadeOutInit = 0;
            v.active      = true;
        }
        LeaveCriticalSection(&cs_);
        return chosen;
    }

    void StopByTag(int tag) {
        if (!inited_ || tag == 0) return;
        EnterCriticalSection(&cs_);
        for (auto& v : voices_) {
            if (v.active && v.tag == tag && v.fadeOutLeft == 0) {
                // ~2.5 ms ramp-down avoids hard-cut click while still stopping immediately
                v.fadeOutInit = 112;
                v.fadeOutLeft = 112;
            }
        }
        LeaveCriticalSection(&cs_);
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
        bool usingAutoRoute = false;
    };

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
    };

    void CleanupEvents() {
        if (stopEvent_)  { CloseHandle(stopEvent_);  stopEvent_  = nullptr; }
        if (readyEvent_) { CloseHandle(readyEvent_); readyEvent_ = nullptr; }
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

    static IAudioClient* ActivateViaDevInterfaceAutoRoute(HMODULE hMmdev) {
        if (!hMmdev) return nullptr;
        auto fnAct = reinterpret_cast<yamato_wasapi_detail::FnActivateAudioInterfaceAsync>(
            GetProcAddress(hMmdev, "ActivateAudioInterfaceAsync"));
        if (!fnAct) return nullptr;

        PWSTR devPath = nullptr;
        if (FAILED(StringFromIID(yamato_wasapi_detail::kDevInterfaceAudioRender, &devPath)) || !devPath) {
            return nullptr;
        }

        HANDLE doneEv = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!doneEv) {
            CoTaskMemFree(devPath);
            return nullptr;
        }

        auto* handler = new yamato_wasapi_detail::ActivateCompletionHandler(doneEv);
        yamato_wasapi_detail::IYmtActivateAudioInterfaceAsyncOperation* op = nullptr;
        HRESULT hr = fnAct(devPath, __uuidof(IAudioClient), nullptr, handler, &op);
        CoTaskMemFree(devPath);

        IAudioClient* client = nullptr;
        if (SUCCEEDED(hr)) {
            if (WaitForSingleObject(doneEv, 3000) == WAIT_OBJECT_0 &&
                handler->IsCompleted() && SUCCEEDED(handler->GetActivateHr())) {
                client = handler->TakeAudioClient();
            }
        }
        if (op) op->Release();
        handler->Release();
        CloseHandle(doneEv);
        return client;
    }

    IAudioClient* ActivateViaDefaultEndpointFallback(IMMDeviceEnumerator* enumerator) {
        if (!enumerator) return nullptr;
        IMMDevice* dev = nullptr;
        HRESULT hr = enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &dev);
        if (FAILED(hr) || !dev) return nullptr;

        IAudioClient* client = nullptr;
        hr = dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&client));
        dev->Release();
        return SUCCEEDED(hr) ? client : nullptr;
    }

    static inline float SoftLimit(float x) {
        // Linear inside [-0.88, 0.88], gentle smooth knee above so concurrent hits never hard-clip
        constexpr float kKnee = 0.88f;
        float ax = std::fabs(x);
        if (ax <= kKnee) return x;
        float over = (ax - kKnee) / (1.0f - kKnee);
        float limited = kKnee + (1.0f - kKnee) * std::tanh(over);
        return (x >= 0.0f) ? limited : -limited;
    }

    bool MixFramesIntoBuffer(BYTE* dst, UINT32 numFrames, const OutputSpec& spec) {
        if (!dst || numFrames == 0) return false;
        const double invDevRate = 44100.0 / double(spec.sampleRate);

        mixL_.assign(numFrames, 0.0f);
        mixR_.assign(numFrames, 0.0f);

        bool anyAudio = false;
        EnterCriticalSection(&cs_);
        for (auto& v : voices_) {
            if (!v.active || !v.pcm || v.totalFrames == 0) continue;
            const int16_t* samples = v.pcm->data();
            const size_t maxIdx = v.totalFrames - 1;
            const double step = double(v.pitch) * invDevRate;
            const float gain = v.volume * (1.0f / 32768.0f);

            for (UINT32 f = 0; f < numFrames; ++f) {
                if (v.srcFrame >= double(v.totalFrames)) {
                    v.active = false;
                    v.pcm.reset();
                    break;
                }
                size_t i0 = static_cast<size_t>(v.srcFrame);
                size_t i1 = (i0 < maxIdx) ? (i0 + 1) : maxIdx;
                float frac = static_cast<float>(v.srcFrame - double(i0));

                float sL = float(samples[i0 * 2 + 0]) * (1.0f - frac) + float(samples[i1 * 2 + 0]) * frac;
                float sR = float(samples[i0 * 2 + 1]) * (1.0f - frac) + float(samples[i1 * 2 + 1]) * frac;

                float env = gain;
                if (v.fadeOutLeft > 0) {
                    env *= float(v.fadeOutLeft) / float(std::max(1, v.fadeOutInit));
                    --v.fadeOutLeft;
                    if (v.fadeOutLeft == 0) {
                        mixL_[f] += sL * env;
                        mixR_[f] += sR * env;
                        anyAudio = true;
                        v.active = false;
                        v.pcm.reset();
                        break;
                    }
                }

                mixL_[f] += sL * env;
                mixR_[f] += sR * env;
                anyAudio = true;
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
                const size_t bytesPerSample = 3;
                for (UINT32 f = 0; f < numFrames; ++f) {
                    float l = SoftLimit(mixL_[f]);
                    float r = SoftLimit(mixR_[f]);
                    BYTE* frame = dst + size_t(f) * ch * bytesPerSample;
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
                        if (ch > 2) std::memset(frame + 6, 0, size_t(ch - 2) * 3);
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

        HMODULE hMmdev = LoadLibraryW(L"mmdevapi.dll");

        // Fallback enumerator + default-device notifier (only triggers reconnect when auto-route isn't active)
        IMMDeviceEnumerator* enumerator = nullptr;
        yamato_wasapi_detail::FallbackDefaultDeviceNotif* notif = nullptr;
        if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                       __uuidof(IMMDeviceEnumerator),
                                       reinterpret_cast<void**>(&enumerator))) && enumerator) {
            notif = new yamato_wasapi_detail::FallbackDefaultDeviceNotif(&reconnectRequested_);
            if (FAILED(enumerator->RegisterEndpointNotificationCallback(notif))) {
                notif->Release();
                notif = nullptr;
            }
        }

        HANDLE sampleEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        bool signaledReady = false;
        bool allowEventDriven = true;

        while (!stopRequested_.load(std::memory_order_acquire)) {
            reconnectRequested_.store(false, std::memory_order_release);

            // 1. Prefer DEVINTERFACE_AUDIO_RENDER (honors Windows 10/11 per-app device routing e.g. CABLE-B + live switching)
            bool usingAutoRoute = false;
            IAudioClient* client = ActivateViaDevInterfaceAutoRoute(hMmdev);
            if (client) {
                usingAutoRoute = true;
            } else {
                client = ActivateViaDefaultEndpointFallback(enumerator);
            }

            if (!client) {
                std::snprintf(backendStatus_, sizeof(backendStatus_), "WASAPI(no-device,retrying)");
                if (!signaledReady && readyEvent_) { SetEvent(readyEvent_); signaledReady = true; }
                WaitForSingleObject(stopEvent_, 500);
                continue;
            }

            WAVEFORMATEX* mixFmt = nullptr;
            OutputSpec spec{};
            spec.usingAutoRoute = usingAutoRoute;

            bool initOk = false;
            constexpr REFERENCE_TIME kBufDur100ns = 40 * 10000; // 40 ms shared buffer

            if (SUCCEEDED(client->GetMixFormat(&mixFmt)) && mixFmt && ParseMixFormat(mixFmt, spec)) {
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
                            // Initialize succeeded but SetEventHandle failed -> cannot re-init same client
                            allowEventDriven = false;
                        }
                    } else {
                        allowEventDriven = false;
                        // Retry cleanly on a fresh IAudioClient in the next loop iteration (polling mode)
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

            // Secondary format fallback via Windows OS resampler (AUTOCONVERTPCM -> 44.1kHz s16 stereo)
            // Only attempted if Initialize was never called yet (i.e. ParseMixFormat rejected exotic device format)
            if (!initOk && (!mixFmt || !ParseMixFormat(mixFmt, spec))) {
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

                // Prime buffer with silence so stream starts cleanly without initial glitch
                BYTE* primeBuf = nullptr;
                if (SUCCEEDED(render->GetBuffer(bufFrames, &primeBuf))) {
                    render->ReleaseBuffer(bufFrames, AUDCLNT_BUFFERFLAGS_SILENT);
                }

                if (SUCCEEDED(client->Start())) {
                    std::snprintf(backendStatus_, sizeof(backendStatus_),
                                  "WASAPI(%s) %uHz %uch %s %s",
                                  usingAutoRoute ? "DEVINTERFACE_AUDIO_RENDER" : "DefaultEndpoint",
                                  spec.sampleRate,
                                  static_cast<unsigned>(spec.channels),
                                  FmtTag(spec.fmt),
                                  spec.useEventDriven ? "ev" : "poll");
                    if (!signaledReady && readyEvent_) { SetEvent(readyEvent_); signaledReady = true; }

                    HANDLE waitHandles[2] = {stopEvent_, sampleEvent};
                    while (!stopRequested_.load(std::memory_order_acquire)) {
                        if (!usingAutoRoute && reconnectRequested_.exchange(false, std::memory_order_acq_rel)) {
                            break; // Default playback endpoint changed on fallback path -> reconnect
                        }

                        if (spec.useEventDriven) {
                            DWORD w = WaitForMultipleObjects(2, waitHandles, FALSE, 50);
                            if (w == WAIT_OBJECT_0) break;
                        } else {
                            if (WaitForSingleObject(stopEvent_, 8) == WAIT_OBJECT_0) break;
                        }

                        UINT32 padding = 0;
                        HRESULT hr = client->GetCurrentPadding(&padding);
                        if (FAILED(hr)) break; // AUDCLNT_E_DEVICE_INVALIDATED / service restart -> reconnect

                        if (padding >= bufFrames) continue;
                        UINT32 avail = bufFrames - padding;

                        BYTE* outBuf = nullptr;
                        hr = render->GetBuffer(avail, &outBuf);
                        if (FAILED(hr)) break;

                        bool hasAudio = MixFramesIntoBuffer(outBuf, avail, spec);
                        hr = render->ReleaseBuffer(avail, hasAudio ? 0 : AUDCLNT_BUFFERFLAGS_SILENT);
                        if (FAILED(hr)) break;
                    }

                    client->Stop();
                }
            }

            if (render) { render->Release(); render = nullptr; }
            if (client) { client->Release(); client = nullptr; }

            if (!signaledReady && readyEvent_) { SetEvent(readyEvent_); signaledReady = true; }

            if (!stopRequested_.load(std::memory_order_acquire)) {
                WaitForSingleObject(stopEvent_, 150);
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
        if (hMmdev) FreeLibrary(hMmdev);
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
    std::atomic<bool> reconnectRequested_{false};
    char backendStatus_[128] = "WASAPI(uninit)";
    bool csInited_ = false;
    bool inited_   = false;
};
