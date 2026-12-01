#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <mmsystem.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

// Zero-dependency 16-voice polyphonic WinMM waveOut mixer pool (44.1 kHz Stereo 16-bit PCM).
// Solves single-channel PlaySoundA cutoff when firing rapid Mirage Blades concurrently with
// Yamato swings, sheath click ("Noto"), and triple Just Judgement Cut loops!
class PolyAudioPool {
public:
    struct SoundClip {
        std::vector<int16_t> pcmStereo; // interleaved L, R @ 44100 Hz
        WAVEFORMATEX fmt{};
    };

    bool Init(int numVoices = 16) {
        if (inited_) return true;
        InitializeCriticalSection(&cs_);
        csInited_ = true;

        WAVEFORMATEX wfx{};
        wfx.wFormatTag = WAVE_FORMAT_PCM;
        wfx.nChannels = 2;
        wfx.nSamplesPerSec = 44100;
        wfx.wBitsPerSample = 16;
        wfx.nBlockAlign = 4;
        wfx.nAvgBytesPerSec = 44100 * 4;

        voices_.resize(static_cast<size_t>(numVoices));
        int opened = 0;
        for (auto& v : voices_) {
            v.hwo = nullptr;
            std::memset(&v.hdr, 0, sizeof(v.hdr));
            v.prepared = false;
            if (waveOutOpen(&v.hwo, WAVE_MAPPER, &wfx, 0, 0, CALLBACK_NULL) == MMSYSERR_NOERROR && v.hwo) {
                ++opened;
            }
        }
        inited_ = (opened > 0);
        return inited_;
    }

    void Shutdown() {
        if (!csInited_) return;
        EnterCriticalSection(&cs_);
        for (auto& v : voices_) {
            if (v.hwo) {
                waveOutReset(v.hwo);
                if (v.prepared) {
                    waveOutUnprepareHeader(v.hwo, &v.hdr, sizeof(WAVEHDR));
                    v.prepared = false;
                }
                waveOutClose(v.hwo);
                v.hwo = nullptr;
            }
            v.activeBuf.clear();
        }
        voices_.clear();
        inited_ = false;
        LeaveCriticalSection(&cs_);
        DeleteCriticalSection(&cs_);
        csInited_ = false;
    }

    static bool LoadWav44kStereo(const char* path, SoundClip& outClip) {
        outClip.pcmStereo.clear();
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

        outClip.pcmStereo.resize(outFrames * 2);
        for (size_t i = 0; i < outFrames; ++i) {
            double srcPos = (sampleRate == 44100) ? double(i) : (double(i) * double(sampleRate) / 44100.0);
            size_t idx0 = std::min(static_cast<size_t>(srcPos), inFrames - 1);
            size_t idx1 = std::min(idx0 + 1, inFrames - 1);
            float frac = static_cast<float>(srcPos - double(idx0));
            float l = fltL[idx0] + (fltL[idx1] - fltL[idx0]) * frac;
            float r = fltR[idx0] + (fltR[idx1] - fltR[idx0]) * frac;
            int il = static_cast<int>(std::round(std::max(-1.0f, std::min(1.0f, l)) * 32767.0f));
            int ir = static_cast<int>(std::round(std::max(-1.0f, std::min(1.0f, r)) * 32767.0f));
            outClip.pcmStereo[i * 2 + 0] = static_cast<int16_t>(il);
            outClip.pcmStereo[i * 2 + 1] = static_cast<int16_t>(ir);
        }
        return true;
    }

    // Play a clip with volume (0..2.0) and pitch (0.5..2.0) on the next free (or oldest) voice.
    int Play(const SoundClip& clip, float volume = 1.0f, float pitch = 1.0f, int tag = 0) {
        if (!inited_ || clip.pcmStereo.empty() || volume <= 0.001f) return -1;

        pitch = std::max(0.45f, std::min(2.20f, pitch));
        volume = std::max(0.0f, std::min(2.0f, volume));

        EnterCriticalSection(&cs_);
        int chosen = -1;
        ULONGLONG oldestTick = ~0ULL;
        int oldestIdx = 0;

        for (size_t i = 0; i < voices_.size(); ++i) {
            auto& v = voices_[i];
            if (!v.hwo) continue;
            if (!v.prepared || (v.hdr.dwFlags & WHDR_DONE) != 0) {
                chosen = static_cast<int>(i);
                break;
            }
            if (v.startTick < oldestTick) {
                oldestTick = v.startTick;
                oldestIdx = static_cast<int>(i);
            }
        }
        if (chosen < 0) chosen = oldestIdx;

        auto& v = voices_[static_cast<size_t>(chosen)];
        if (v.hwo) {
            if (v.prepared) {
                waveOutReset(v.hwo);
                waveOutUnprepareHeader(v.hwo, &v.hdr, sizeof(WAVEHDR));
                v.prepared = false;
            }

            size_t inFrames = clip.pcmStereo.size() / 2;
            size_t outFrames = (std::fabs(pitch - 1.0f) < 0.005f)
                ? inFrames
                : static_cast<size_t>(std::max<double>(1.0, std::round(double(inFrames) / double(pitch))));

            v.activeBuf.resize(outFrames * 2);
            for (size_t f = 0; f < outFrames; ++f) {
                double srcF = double(f) * double(pitch);
                size_t i0 = std::min(static_cast<size_t>(srcF), inFrames - 1);
                size_t i1 = std::min(i0 + 1, inFrames - 1);
                float t = static_cast<float>(srcF - double(i0));
                float l = (clip.pcmStereo[i0 * 2] * (1.0f - t) + clip.pcmStereo[i1 * 2] * t) * volume;
                float r = (clip.pcmStereo[i0 * 2 + 1] * (1.0f - t) + clip.pcmStereo[i1 * 2 + 1] * t) * volume;
                v.activeBuf[f * 2 + 0] = static_cast<int16_t>(std::max(-32768.0f, std::min(32767.0f, l)));
                v.activeBuf[f * 2 + 1] = static_cast<int16_t>(std::max(-32768.0f, std::min(32767.0f, r)));
            }

            std::memset(&v.hdr, 0, sizeof(WAVEHDR));
            v.hdr.lpData = reinterpret_cast<LPSTR>(v.activeBuf.data());
            v.hdr.dwBufferLength = static_cast<DWORD>(v.activeBuf.size() * sizeof(int16_t));
            if (waveOutPrepareHeader(v.hwo, &v.hdr, sizeof(WAVEHDR)) == MMSYSERR_NOERROR) {
                v.prepared = true;
                v.tag = tag;
                v.startTick = GetTickCount64();
                waveOutWrite(v.hwo, &v.hdr, sizeof(WAVEHDR));
            }
        }
        LeaveCriticalSection(&cs_);
        return chosen;
    }

    void StopByTag(int tag) {
        if (!inited_ || tag == 0) return;
        EnterCriticalSection(&cs_);
        for (auto& v : voices_) {
            if (v.hwo && v.prepared && v.tag == tag && (v.hdr.dwFlags & WHDR_DONE) == 0) {
                waveOutReset(v.hwo);
                waveOutUnprepareHeader(v.hwo, &v.hdr, sizeof(WAVEHDR));
                v.prepared = false;
            }
        }
        LeaveCriticalSection(&cs_);
    }

private:
    struct Voice {
        HWAVEOUT hwo = nullptr;
        WAVEHDR hdr{};
        std::vector<int16_t> activeBuf;
        ULONGLONG startTick = 0;
        int tag = 0;
        bool prepared = false;
    };

    CRITICAL_SECTION cs_{};
    std::vector<Voice> voices_;
    bool csInited_ = false;
    bool inited_ = false;
};
