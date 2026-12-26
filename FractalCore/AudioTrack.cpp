#include "AudioTrack.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <numbers>
#include <stdexcept>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <objbase.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mftransform.h>
#include <mferror.h>
#include <wrl/client.h>

#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfreadwrite.lib")
#pragma comment(lib, "mfuuid.lib")
#endif

namespace Fractal
{
    namespace
    {
        constexpr uint32_t kTargetSampleRate = 48000u;
        constexpr uint16_t kTargetChannels = 2u;

        uint16_t ReadLe16(const uint8_t* p) noexcept
        {
            return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
        }

        uint32_t ReadLe32(const uint8_t* p) noexcept
        {
            return static_cast<uint32_t>(p[0]) |
                   (static_cast<uint32_t>(p[1]) << 8) |
                   (static_cast<uint32_t>(p[2]) << 16) |
                   (static_cast<uint32_t>(p[3]) << 24);
        }

        void WriteLe16(std::ofstream& out, uint16_t v)
        {
            const uint8_t b[2]{ static_cast<uint8_t>(v & 0xFFu), static_cast<uint8_t>((v >> 8) & 0xFFu) };
            out.write(reinterpret_cast<const char*>(b), 2);
        }

        void WriteLe32(std::ofstream& out, uint32_t v)
        {
            const uint8_t b[4]{
                static_cast<uint8_t>(v & 0xFFu),
                static_cast<uint8_t>((v >> 8) & 0xFFu),
                static_cast<uint8_t>((v >> 16) & 0xFFu),
                static_cast<uint8_t>((v >> 24) & 0xFFu)
            };
            out.write(reinterpret_cast<const char*>(b), 4);
        }

        std::wstring LowercaseExt(const std::wstring& path)
        {
            std::wstring ext = std::filesystem::path(path).extension().wstring();
            for (wchar_t& ch : ext) ch = static_cast<wchar_t>(std::towlower(ch));
            return ext;
        }

        void ApplyTrimAndFadeOut(DecodedAudioTrack& track, double maxDurationSeconds)
        {
            if (track.Empty() || !(maxDurationSeconds > 0.0) || !std::isfinite(maxDurationSeconds))
            {
                return;
            }
            const size_t maxFrames = static_cast<size_t>(std::max<long long>(1LL, std::llround(maxDurationSeconds * track.sampleRate)));
            const size_t curFrames = track.FrameCount();
            if (curFrames == maxFrames) return;

            if (curFrames < maxFrames)
            {
                // Zero-pad trailing silence when the soundtrack is shorter than the movie.
                track.interleavedPcm.resize(maxFrames * track.channels, 0.0f);
                return;
            }

            track.interleavedPcm.resize(maxFrames * track.channels);
            // Smooth 50 ms raised-cosine fade-out so trimmed soundtracks end cleanly without pops.
            const size_t fadeFrames = std::min(maxFrames, static_cast<size_t>(track.sampleRate / 20u));
            const size_t fadeStart = maxFrames - fadeFrames;
            for (size_t i = 0; i < fadeFrames; ++i)
            {
                const float t = static_cast<float>(i + 1) / static_cast<float>(fadeFrames);
                const float gain = 0.5f * (1.0f + std::cos(std::numbers::pi_v<float> * t));
                const size_t base = (fadeStart + i) * track.channels;
                for (uint16_t c = 0; c < track.channels; ++c)
                {
                    track.interleavedPcm[base + c] *= gain;
                }
            }
        }

        std::vector<float> ResampleStereoLinear(
            const std::vector<float>& srcStereo,
            uint32_t srcRate,
            uint32_t dstRate)
        {
            const size_t srcFrames = srcStereo.size() / 2;
            if (srcFrames == 0 || srcRate == 0 || dstRate == 0) return {};
            if (srcRate == dstRate) return srcStereo;

            const size_t dstFrames = static_cast<size_t>(std::max<long long>(
                1LL,
                std::llround(static_cast<double>(srcFrames) * static_cast<double>(dstRate) / static_cast<double>(srcRate))));
            std::vector<float> dst(dstFrames * 2u, 0.0f);
            const double step = static_cast<double>(srcRate) / static_cast<double>(dstRate);
            for (size_t i = 0; i < dstFrames; ++i)
            {
                const double pos = static_cast<double>(i) * step;
                const size_t idx0 = std::min(srcFrames - 1, static_cast<size_t>(pos));
                const size_t idx1 = std::min(srcFrames - 1, idx0 + 1);
                const float frac = static_cast<float>(pos - static_cast<double>(idx0));
                dst[i * 2u] = srcStereo[idx0 * 2u] + (srcStereo[idx1 * 2u] - srcStereo[idx0 * 2u]) * frac;
                dst[i * 2u + 1u] = srcStereo[idx0 * 2u + 1u] + (srcStereo[idx1 * 2u + 1u] - srcStereo[idx0 * 2u + 1u]) * frac;
            }
            return dst;
        }

#ifdef _WIN32
        using Microsoft::WRL::ComPtr;

        struct ScopedMfComMta
        {
            HRESULT comHr{ S_OK };
            bool comHere{ false };
            bool mfHere{ false };

            ScopedMfComMta()
            {
                APTTYPE aptType{};
                APTTYPEQUALIFIER aptQual{};
                if (FAILED(CoGetApartmentType(&aptType, &aptQual)))
                {
                    comHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                    if (SUCCEEDED(comHr)) comHere = true;
                }
                if (SUCCEEDED(MFStartup(MF_VERSION)))
                {
                    mfHere = true;
                }
            }

            bool Ok() const noexcept
            {
                return (SUCCEEDED(comHr) || comHr == RPC_E_CHANGED_MODE) && mfHere;
            }

            ~ScopedMfComMta() noexcept
            {
                if (mfHere) MFShutdown();
                if (comHere) CoUninitialize();
            }
        };

        DecodedAudioTrack LoadAudioTrackWithMf(
            const std::wstring& path,
            double startOffsetSeconds,
            double maxDurationSeconds,
            const std::atomic<bool>* cancel)
        {
            ScopedMfComMta mf;
            if (!mf.Ok())
            {
                throw std::runtime_error("Failed to initialize Windows Media Foundation for audio decoding.");
            }

            ComPtr<IMFSourceReader> reader;
            HRESULT hr = MFCreateSourceReaderFromURL(path.c_str(), nullptr, &reader);
            if (FAILED(hr) || !reader)
            {
                throw std::runtime_error("Unable to open audio file with Media Foundation.");
            }

            reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE);
            hr = reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), TRUE);
            if (FAILED(hr))
            {
                throw std::runtime_error("Selected file does not contain a readable audio stream.");
            }

            double totalSourceDuration = 0.0;
            PROPVARIANT durVar{};
            PropVariantInit(&durVar);
            if (SUCCEEDED(reader->GetPresentationAttribute(
                    static_cast<DWORD>(MF_SOURCE_READER_MEDIASOURCE), MF_PD_DURATION, &durVar)))
            {
                if (durVar.vt == VT_UI8)
                {
                    totalSourceDuration = static_cast<double>(durVar.uhVal.QuadPart) / 10'000'000.0;
                }
                else if (durVar.vt == VT_I8 && durVar.hVal.QuadPart > 0)
                {
                    totalSourceDuration = static_cast<double>(durVar.hVal.QuadPart) / 10'000'000.0;
                }
            }
            PropVariantClear(&durVar);

            ComPtr<IMFMediaType> outType;
            if (FAILED(MFCreateMediaType(&outType)) || !outType)
            {
                throw std::runtime_error("Failed to create Media Foundation PCM audio output type.");
            }
            outType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
            outType->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_Float);
            outType->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, kTargetChannels);
            outType->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, kTargetSampleRate);
            outType->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 32u);
            outType->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, kTargetChannels * 4u);
            outType->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, kTargetSampleRate * kTargetChannels * 4u);

            hr = reader->SetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), nullptr, outType.Get());
            if (FAILED(hr))
            {
                throw std::runtime_error("Media Foundation could not decode the audio stream to 48 kHz stereo float PCM.");
            }

            const double safeOffset = (std::isfinite(startOffsetSeconds) && startOffsetSeconds > 0.0)
                ? startOffsetSeconds : 0.0;
            const LONGLONG startTicks = static_cast<LONGLONG>(std::llround(safeOffset * 10'000'000.0));
            if (startTicks > 0)
            {
                PROPVARIANT posVar{};
                PropVariantInit(&posVar);
                posVar.vt = VT_I8;
                posVar.hVal.QuadPart = startTicks;
                reader->SetCurrentPosition(GUID_NULL, posVar);
                PropVariantClear(&posVar);
            }

            DecodedAudioTrack track{};
            track.sampleRate = kTargetSampleRate;
            track.channels = kTargetChannels;
            track.totalSourceDurationSeconds = totalSourceDuration;

            const size_t maxFramesTarget = (std::isfinite(maxDurationSeconds) && maxDurationSeconds > 0.0)
                ? static_cast<size_t>(std::llround((maxDurationSeconds + 0.15) * kTargetSampleRate))
                : static_cast<size_t>(0);

            if (maxFramesTarget > 0)
            {
                track.interleavedPcm.reserve(std::min<size_t>(maxFramesTarget, static_cast<size_t>(kTargetSampleRate) * 3600u) * 2u);
            }

            bool pastStartOffset = (startTicks <= 0);
            for (;;)
            {
                if (cancel && cancel->load(std::memory_order_relaxed))
                {
                    return {};
                }
                DWORD streamFlags = 0;
                LONGLONG sampleTime = 0;
                ComPtr<IMFSample> sample;
                hr = reader->ReadSample(
                    static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM),
                    0,
                    nullptr,
                    &streamFlags,
                    &sampleTime,
                    &sample);
                if (FAILED(hr))
                {
                    throw std::runtime_error("Error while decoding audio stream.");
                }
                if ((streamFlags & MF_SOURCE_READERF_ENDOFSTREAM) != 0)
                {
                    break;
                }
                if (!sample) continue;

                ComPtr<IMFMediaBuffer> buf;
                if (FAILED(sample->ConvertToContiguousBuffer(&buf)) || !buf) continue;
                BYTE* raw = nullptr;
                DWORD rawBytes = 0;
                if (FAILED(buf->Lock(&raw, nullptr, &rawBytes)) || !raw) continue;
                struct UnlockGuard { IMFMediaBuffer* b; ~UnlockGuard() noexcept { b->Unlock(); } } unlock{ buf.Get() };

                const size_t frameCount = rawBytes / (sizeof(float) * kTargetChannels);
                if (frameCount == 0) continue;
                const auto* floats = reinterpret_cast<const float*>(raw);

                size_t skipFrames = 0;
                if (!pastStartOffset)
                {
                    const LONGLONG sampleEndTicks = sampleTime +
                        static_cast<LONGLONG>(std::llround(static_cast<double>(frameCount) * 10'000'000.0 / kTargetSampleRate));
                    if (sampleEndTicks <= startTicks)
                    {
                        continue;
                    }
                    if (sampleTime < startTicks)
                    {
                        const double skipSec = static_cast<double>(startTicks - sampleTime) / 10'000'000.0;
                        skipFrames = std::min(frameCount, static_cast<size_t>(std::llround(skipSec * kTargetSampleRate)));
                    }
                    pastStartOffset = true;
                }

                const size_t takeFrames = frameCount - skipFrames;
                if (takeFrames > 0)
                {
                    const size_t base = skipFrames * kTargetChannels;
                    const size_t prevSize = track.interleavedPcm.size();
                    track.interleavedPcm.resize(prevSize + takeFrames * kTargetChannels);
                    for (size_t i = 0; i < takeFrames * kTargetChannels; ++i)
                    {
                        const float v = floats[base + i];
                        track.interleavedPcm[prevSize + i] = std::isfinite(v) ? std::clamp(v, -1.0f, 1.0f) : 0.0f;
                    }
                }

                if (maxFramesTarget > 0 && track.FrameCount() >= maxFramesTarget)
                {
                    break;
                }
            }

            if (track.totalSourceDurationSeconds <= 0.0 && !track.Empty())
            {
                track.totalSourceDurationSeconds = safeOffset + track.DurationSeconds();
            }
            ApplyTrimAndFadeOut(track, maxDurationSeconds);
            return track;
        }
#endif
    }

    DecodedAudioTrack LoadWavPcm(
        const std::wstring& path,
        double startOffsetSeconds,
        double maxDurationSeconds)
    {
        std::ifstream file(std::filesystem::path(path), std::ios::binary);
        if (!file)
        {
            throw std::runtime_error("Cannot open WAV audio file.");
        }
        std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        if (bytes.size() < 44 ||
            std::memcmp(bytes.data(), "RIFF", 4) != 0 ||
            std::memcmp(bytes.data() + 8, "WAVE", 4) != 0)
        {
            throw std::runtime_error("File is not a valid RIFF WAVE audio file.");
        }

        uint16_t audioFormat = 0;
        uint16_t channels = 0;
        uint32_t sampleRate = 0;
        uint16_t bitsPerSample = 0;
        bool hasFmt = false;
        const uint8_t* dataPtr = nullptr;
        size_t dataSize = 0;

        size_t offset = 12;
        while (offset + 8 <= bytes.size())
        {
            const uint8_t* hdr = bytes.data() + offset;
            const uint32_t chunkSize = ReadLe32(hdr + 4);
            const size_t chunkStart = offset + 8;
            if (chunkStart + chunkSize > bytes.size())
            {
                break;
            }
            if (std::memcmp(hdr, "fmt ", 4) == 0 && chunkSize >= 16)
            {
                audioFormat = ReadLe16(bytes.data() + chunkStart);
                channels = ReadLe16(bytes.data() + chunkStart + 2);
                sampleRate = ReadLe32(bytes.data() + chunkStart + 4);
                bitsPerSample = ReadLe16(bytes.data() + chunkStart + 14);
                if (audioFormat == 0xFFFEu && chunkSize >= 40)
                {
                    audioFormat = ReadLe16(bytes.data() + chunkStart + 24);
                }
                hasFmt = true;
            }
            else if (std::memcmp(hdr, "data", 4) == 0)
            {
                dataPtr = bytes.data() + chunkStart;
                dataSize = chunkSize;
            }
            offset = chunkStart + chunkSize + (chunkSize & 1u);
        }

        if (!hasFmt || !dataPtr || channels == 0 || sampleRate < 8000u || sampleRate > 384000u)
        {
            throw std::runtime_error("Unsupported or incomplete WAV audio format.");
        }
        const bool isFloat = (audioFormat == 3u && bitsPerSample == 32u);
        const bool isPcm = (audioFormat == 1u && (bitsPerSample == 16u || bitsPerSample == 24u || bitsPerSample == 32u));
        if (!isFloat && !isPcm)
        {
            throw std::runtime_error("WAV file must use 16/24/32-bit PCM or 32-bit IEEE float.");
        }

        const size_t bytesPerSample = bitsPerSample / 8u;
        const size_t frameStride = bytesPerSample * channels;
        const size_t totalFrames = dataSize / frameStride;
        const double totalDuration = static_cast<double>(totalFrames) / static_cast<double>(sampleRate);

        const double safeOffset = (std::isfinite(startOffsetSeconds) && startOffsetSeconds > 0.0)
            ? startOffsetSeconds : 0.0;
        const size_t startFrame = std::min(totalFrames, static_cast<size_t>(std::llround(safeOffset * sampleRate)));
        size_t takeFrames = totalFrames - startFrame;
        if (std::isfinite(maxDurationSeconds) && maxDurationSeconds > 0.0)
        {
            const size_t maxSrcFrames = static_cast<size_t>(std::llround((maxDurationSeconds + 0.1) * sampleRate));
            takeFrames = std::min(takeFrames, maxSrcFrames);
        }

        auto readSample = [&](const uint8_t* p) noexcept -> float
        {
            if (isFloat)
            {
                float v = 0.0f;
                std::memcpy(&v, p, sizeof(float));
                return std::isfinite(v) ? std::clamp(v, -1.0f, 1.0f) : 0.0f;
            }
            if (bitsPerSample == 16u)
            {
                const int16_t s = static_cast<int16_t>(ReadLe16(p));
                return static_cast<float>(s) / 32768.0f;
            }
            if (bitsPerSample == 24u)
            {
                int32_t v = static_cast<int32_t>(p[0]) | (static_cast<int32_t>(p[1]) << 8) | (static_cast<int32_t>(p[2]) << 16);
                if (v & 0x00800000) v |= 0xFF000000;
                return static_cast<float>(v) / 8388608.0f;
            }
            const int32_t v = static_cast<int32_t>(ReadLe32(p));
            return static_cast<float>(v) / 2147483648.0f;
        };

        std::vector<float> srcStereo(takeFrames * 2u, 0.0f);
        for (size_t f = 0; f < takeFrames; ++f)
        {
            const uint8_t* fp = dataPtr + (startFrame + f) * frameStride;
            const float left = readSample(fp);
            const float right = (channels >= 2u) ? readSample(fp + bytesPerSample) : left;
            srcStereo[f * 2u] = left;
            srcStereo[f * 2u + 1u] = right;
        }

        DecodedAudioTrack track{};
        track.sampleRate = kTargetSampleRate;
        track.channels = kTargetChannels;
        track.totalSourceDurationSeconds = totalDuration;
        track.interleavedPcm = ResampleStereoLinear(srcStereo, sampleRate, kTargetSampleRate);
        ApplyTrimAndFadeOut(track, maxDurationSeconds);
        return track;
    }

    void WriteWavPcm(const std::wstring& path, const DecodedAudioTrack& track)
    {
        if (track.Empty() || track.channels == 0 || track.sampleRate == 0)
        {
            throw std::invalid_argument("Cannot write empty audio track to WAV.");
        }
        std::ofstream out(std::filesystem::path(path), std::ios::binary | std::ios::trunc);
        if (!out)
        {
            throw std::runtime_error("Cannot open output WAV file for writing.");
        }
        const uint32_t sampleCount = static_cast<uint32_t>(track.interleavedPcm.size());
        const uint32_t dataBytes = sampleCount * 2u;
        const uint32_t riffSize = 36u + dataBytes;

        out.write("RIFF", 4);
        WriteLe32(out, riffSize);
        out.write("WAVE", 4);
        out.write("fmt ", 4);
        WriteLe32(out, 16u);
        WriteLe16(out, 1u); // PCM
        WriteLe16(out, track.channels);
        WriteLe32(out, track.sampleRate);
        WriteLe32(out, track.sampleRate * track.channels * 2u);
        WriteLe16(out, static_cast<uint16_t>(track.channels * 2u));
        WriteLe16(out, 16u);
        out.write("data", 4);
        WriteLe32(out, dataBytes);

        for (float s : track.interleavedPcm)
        {
            const float clamped = std::isfinite(s) ? std::clamp(s, -1.0f, 1.0f) : 0.0f;
            const int32_t scaled = static_cast<int32_t>(std::lround(clamped * 32767.0f));
            const int16_t pcm16 = static_cast<int16_t>(std::clamp(scaled, -32768, 32767));
            WriteLe16(out, static_cast<uint16_t>(pcm16));
        }
    }

    double ProbeAudioTrackDuration(const std::wstring& path)
    {
        if (path.empty()) return 0.0;
#ifdef _WIN32
        try
        {
            ScopedMfComMta mf;
            if (mf.Ok())
            {
                ComPtr<IMFSourceReader> reader;
                if (SUCCEEDED(MFCreateSourceReaderFromURL(path.c_str(), nullptr, &reader)) && reader)
                {
                    PROPVARIANT durVar{};
                    PropVariantInit(&durVar);
                    double dur = 0.0;
                    if (SUCCEEDED(reader->GetPresentationAttribute(
                            static_cast<DWORD>(MF_SOURCE_READER_MEDIASOURCE), MF_PD_DURATION, &durVar)))
                    {
                        if (durVar.vt == VT_UI8) dur = static_cast<double>(durVar.uhVal.QuadPart) / 10'000'000.0;
                        else if (durVar.vt == VT_I8 && durVar.hVal.QuadPart > 0) dur = static_cast<double>(durVar.hVal.QuadPart) / 10'000'000.0;
                    }
                    PropVariantClear(&durVar);
                    if (dur > 0.0) return dur;
                }
            }
        }
        catch (...)
        {
        }
#endif
        if (LowercaseExt(path) == L".wav")
        {
            try
            {
                const auto wav = LoadWavPcm(path, 0.0, 0.1);
                return wav.totalSourceDurationSeconds;
            }
            catch (...)
            {
            }
        }
        return 0.0;
    }

    DecodedAudioTrack LoadAudioTrack(
        const std::wstring& path,
        double startOffsetSeconds,
        double maxDurationSeconds,
        const std::atomic<bool>* cancel)
    {
        if (path.empty())
        {
            throw std::invalid_argument("Audio soundtrack path is empty.");
        }
#ifdef _WIN32
        try
        {
            return LoadAudioTrackWithMf(path, startOffsetSeconds, maxDurationSeconds, cancel);
        }
        catch (...)
        {
            if (LowercaseExt(path) == L".wav")
            {
                return LoadWavPcm(path, startOffsetSeconds, maxDurationSeconds);
            }
            throw;
        }
#else
        (void)cancel;
        return LoadWavPcm(path, startOffsetSeconds, maxDurationSeconds);
#endif
    }

    std::vector<MovieAudioFrame> BuildMovieAudioTimeline(
        const DecodedAudioTrack& track,
        int fps,
        uint32_t totalVideoFrames,
        const AudioReactivitySettings& rawSettings,
        bool isJulia)
    {
        std::vector<MovieAudioFrame> timeline(totalVideoFrames);
        if (totalVideoFrames == 0 || fps <= 0) return timeline;

        AudioReactivitySettings settings = rawSettings;
        settings.Sanitize();

        const uint32_t sr = (track.sampleRate > 0) ? track.sampleRate : kTargetSampleRate;
        const size_t totalPcmFrames = track.FrameCount();
        std::vector<float> mono(totalPcmFrames, 0.0f);
        if (track.channels == 1u)
        {
            std::copy(track.interleavedPcm.begin(), track.interleavedPcm.end(), mono.begin());
        }
        else if (track.channels >= 2u)
        {
            const float invCh = 1.0f / static_cast<float>(track.channels);
            for (size_t i = 0; i < totalPcmFrames; ++i)
            {
                float sum = 0.0f;
                const size_t base = i * track.channels;
                for (uint16_t c = 0; c < track.channels; ++c)
                {
                    sum += track.interleavedPcm[base + c];
                }
                mono[i] = sum * invCh;
            }
        }

        AudioSpectrumAnalyzer analyzer;
        AudioModulationEvaluator evaluator;
        std::vector<double> zoomMults(totalVideoFrames, 1.0);
        const double dt = 1.0 / static_cast<double>(fps);
        std::vector<float> silenceScratch;

        for (uint32_t f = 0; f < totalVideoFrames; ++f)
        {
            const size_t s0 = static_cast<size_t>(std::floor(static_cast<double>(f) * static_cast<double>(sr) / static_cast<double>(fps)));
            const size_t s1 = static_cast<size_t>(std::floor(static_cast<double>(f + 1u) * static_cast<double>(sr) / static_cast<double>(fps)));
            const size_t chunkLen = (s1 > s0) ? (s1 - s0) : 1u;

            if (s0 < mono.size())
            {
                const size_t avail = std::min(chunkLen, mono.size() - s0);
                analyzer.PushSamples(mono.data() + s0, avail, sr);
                if (avail < chunkLen)
                {
                    silenceScratch.assign(chunkLen - avail, 0.0f);
                    analyzer.PushSamples(silenceScratch.data(), silenceScratch.size(), sr);
                }
            }
            else
            {
                silenceScratch.assign(chunkLen, 0.0f);
                analyzer.PushSamples(silenceScratch.data(), silenceScratch.size(), sr);
            }

            const AudioFrameMetrics metrics = analyzer.Analyze(dt, settings.smoothing);
            const AudioModulationState mod = evaluator.Step(metrics, settings, dt);

            auto& out = timeline[f];
            out.phaseOffsetDelta = mod.phaseDelta;
            out.frequencyScale = mod.frequencyScale;
            out.lightStrengthScale = mod.lightStrengthScale;
            out.lightAzimuthDeltaDeg = mod.lightAzimuthDeltaDeg;
            out.juliaOffsetX = isJulia ? mod.juliaOffsetX : 0.0;
            out.juliaOffsetY = isJulia ? mod.juliaOffsetY : 0.0;
            zoomMults[f] = std::max(0.1, mod.zoomSpeedMultiplier);
        }

        if (totalVideoFrames == 1)
        {
            timeline[0].zoomProgress = 0.0;
            return timeline;
        }

        // Trapezoidal integration of zoomSpeedMultiplier normalized cleanly onto [0.0, 1.0]
        // so movies preserve exact start.zoom -> endZoom while pulsing smoothly on bass/beats.
        std::vector<double> cum(totalVideoFrames, 0.0);
        for (uint32_t f = 1; f < totalVideoFrames; ++f)
        {
            cum[f] = cum[f - 1] + 0.5 * (zoomMults[f - 1] + zoomMults[f]);
        }
        const double totalWeight = (cum.back() > 1e-9) ? cum.back() : static_cast<double>(totalVideoFrames - 1);
        timeline[0].zoomProgress = 0.0;
        for (uint32_t f = 1; f + 1 < totalVideoFrames; ++f)
        {
            timeline[f].zoomProgress = std::clamp(cum[f] / totalWeight, 0.0, 1.0);
        }
        timeline[totalVideoFrames - 1].zoomProgress = 1.0;

        return timeline;
    }

    std::vector<uint8_t> BuildAacLcAudioSpecificConfig(uint32_t sampleRate, uint16_t channels)
    {
        static constexpr std::array<uint32_t, 13> kSampleRates{
            96000u, 88200u, 64000u, 48000u, 44100u, 32000u, 24000u,
            22050u, 16000u, 12000u, 11025u, 8000u, 7350u
        };
        uint32_t srIdx = 3u; // 48000 Hz default
        for (uint32_t i = 0; i < kSampleRates.size(); ++i)
        {
            if (kSampleRates[i] == sampleRate)
            {
                srIdx = i;
                break;
            }
        }
        const uint32_t chCfg = std::clamp<uint32_t>(channels, 1u, 6u);
        const uint16_t asc = static_cast<uint16_t>((2u << 11) | (srIdx << 7) | (chCfg << 3));
        return { static_cast<uint8_t>((asc >> 8) & 0xFFu), static_cast<uint8_t>(asc & 0xFFu) };
    }

    bool HasAacEncoderMft() noexcept
    {
#ifndef _WIN32
        return false;
#else
        try
        {
            ScopedMfComMta mf;
            if (!mf.Ok()) return false;
            MFT_REGISTER_TYPE_INFO outInfo{ MFMediaType_Audio, MFAudioFormat_AAC };
            IMFActivate** activates = nullptr;
            UINT32 count = 0;
            const HRESULT hr = MFTEnumEx(
                MFT_CATEGORY_AUDIO_ENCODER,
                MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_LOCALMFT | MFT_ENUM_FLAG_SORTANDFILTER,
                nullptr,
                &outInfo,
                &activates,
                &count);
            bool found = (SUCCEEDED(hr) && count > 0 && activates != nullptr);
            if (activates)
            {
                for (UINT32 i = 0; i < count; ++i)
                {
                    if (activates[i]) activates[i]->Release();
                }
                CoTaskMemFree(activates);
            }
            return found;
        }
        catch (...)
        {
            return false;
        }
#endif
    }

    EncodedAacTrack EncodeStereoPcmToAac(
        const DecodedAudioTrack& track,
        uint32_t bitrateBps,
        const std::atomic<bool>* cancel)
    {
        if (track.Empty())
        {
            throw std::invalid_argument("Cannot encode an empty audio track.");
        }
#ifndef _WIN32
        (void)bitrateBps;
        (void)cancel;
        throw std::runtime_error("AAC encoding via Media Foundation requires Windows.");
#else
        ScopedMfComMta mf;
        if (!mf.Ok())
        {
            throw std::runtime_error("Failed to initialize Windows Media Foundation for AAC encoding.");
        }

        MFT_REGISTER_TYPE_INFO outInfo{ MFMediaType_Audio, MFAudioFormat_AAC };
        IMFActivate** activates = nullptr;
        UINT32 count = 0;
        HRESULT hr = MFTEnumEx(
            MFT_CATEGORY_AUDIO_ENCODER,
            MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_LOCALMFT | MFT_ENUM_FLAG_SORTANDFILTER,
            nullptr,
            &outInfo,
            &activates,
            &count);
        if (FAILED(hr) || count == 0 || !activates)
        {
            if (activates) CoTaskMemFree(activates);
            throw std::runtime_error("Windows Media Foundation AAC audio encoder is unavailable on this system.");
        }

        ComPtr<IMFTransform> encoder;
        for (UINT32 i = 0; i < count; ++i)
        {
            if (!encoder && activates[i])
            {
                activates[i]->ActivateObject(IID_PPV_ARGS(&encoder));
            }
            if (activates[i]) activates[i]->Release();
        }
        CoTaskMemFree(activates);

        if (!encoder)
        {
            throw std::runtime_error("Failed to activate Windows Media Foundation AAC audio encoder.");
        }

        const uint32_t sr = (track.sampleRate > 0) ? track.sampleRate : kTargetSampleRate;
        const uint16_t ch = kTargetChannels;

        // Windows MF AAC Encoder requires 16-bit PCM input negotiated before output type.
        ComPtr<IMFMediaType> inType;
        if (FAILED(MFCreateMediaType(&inType)) || !inType)
        {
            throw std::runtime_error("Failed to create PCM input media type for AAC encoder.");
        }
        inType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        inType->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
        inType->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16u);
        inType->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, sr);
        inType->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, ch);
        inType->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, ch * 2u);
        inType->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, sr * ch * 2u);

        hr = encoder->SetInputType(0, inType.Get(), 0);
        if (FAILED(hr))
        {
            throw std::runtime_error("AAC encoder rejected 48 kHz 16-bit stereo PCM input.");
        }

        const std::array<uint32_t, 3> candidateBitrates{
            std::clamp<uint32_t>(bitrateBps, 96000u, 192000u),
            192000u,
            128000u
        };
        uint32_t negotiatedBitrate = 192000u;
        bool outputSet = false;
        for (uint32_t bps : candidateBitrates)
        {
            ComPtr<IMFMediaType> outType;
            if (FAILED(MFCreateMediaType(&outType)) || !outType) continue;
            outType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
            outType->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC);
            outType->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16u);
            outType->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, sr);
            outType->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, ch);
            outType->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, bps / 8u);
            outType->SetUINT32(MF_MT_AAC_PAYLOAD_TYPE, 0u); // Raw AAC frames (ISO BMFF mp4a)
            outType->SetUINT32(MF_MT_AAC_AUDIO_PROFILE_LEVEL_INDICATION, 0x29u);
            if (SUCCEEDED(encoder->SetOutputType(0, outType.Get(), 0)))
            {
                negotiatedBitrate = bps;
                outputSet = true;
                break;
            }
        }
        if (!outputSet)
        {
            throw std::runtime_error("AAC encoder rejected raw AAC-LC output configuration.");
        }

        EncodedAacTrack result{};
        result.sampleRate = sr;
        result.channels = ch;
        result.avgBitrate = negotiatedBitrate;
        result.maxBitrate = negotiatedBitrate;

        // Extract AudioSpecificConfig from MF_MT_USER_DATA (trailing bytes after 12-byte HEAACWAVEINFO tail).
        ComPtr<IMFMediaType> currentOutType;
        if (SUCCEEDED(encoder->GetOutputCurrentType(0, &currentOutType)) && currentOutType)
        {
            UINT32 userDataLen = 0;
            if (SUCCEEDED(currentOutType->GetBlobSize(MF_MT_USER_DATA, &userDataLen)) && userDataLen >= 14u)
            {
                std::vector<uint8_t> blob(userDataLen);
                if (SUCCEEDED(currentOutType->GetBlob(MF_MT_USER_DATA, blob.data(), userDataLen, &userDataLen)) &&
                    userDataLen >= 14u)
                {
                    result.audioSpecificConfig.assign(blob.begin() + 12, blob.begin() + userDataLen);
                }
            }
        }
        if (result.audioSpecificConfig.size() < 2u)
        {
            result.audioSpecificConfig = BuildAacLcAudioSpecificConfig(sr, ch);
        }

        MFT_OUTPUT_STREAM_INFO streamInfo{};
        encoder->GetOutputStreamInfo(0, &streamInfo);
        const bool mftProvidesSample =
            ((streamInfo.dwFlags & MFT_OUTPUT_STREAM_PROVIDES_SAMPLES) != 0) ||
            ((streamInfo.dwFlags & MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES) != 0);
        const DWORD outBufBytes = std::max<DWORD>(streamInfo.cbSize, 8192u);

        auto drainOutputs = [&]()
        {
            for (;;)
            {
                MFT_OUTPUT_DATA_BUFFER outBuf{};
                ComPtr<IMFSample> allocatedSample;
                if (!mftProvidesSample)
                {
                    if (FAILED(MFCreateSample(&allocatedSample)) || !allocatedSample) break;
                    ComPtr<IMFMediaBuffer> buf;
                    if (FAILED(MFCreateMemoryBuffer(outBufBytes, &buf)) || !buf) break;
                    allocatedSample->AddBuffer(buf.Get());
                    outBuf.pSample = allocatedSample.Get();
                }

                DWORD status = 0;
                const HRESULT outHr = encoder->ProcessOutput(0, 1, &outBuf, &status);
                if (outBuf.pEvents) outBuf.pEvents->Release();

                if (outHr == MF_E_TRANSFORM_NEED_MORE_INPUT)
                {
                    break;
                }
                if (outHr == MF_E_TRANSFORM_STREAM_CHANGE)
                {
                    continue;
                }
                if (FAILED(outHr))
                {
                    if (mftProvidesSample && outBuf.pSample) outBuf.pSample->Release();
                    break;
                }

                IMFSample* readySample = outBuf.pSample;
                struct ReleaseProvided
                {
                    IMFSample* s{ nullptr };
                    bool owned{ false };
                    ~ReleaseProvided() noexcept { if (owned && s) s->Release(); }
                } sampleGuard{ readySample, mftProvidesSample };

                if (!readySample) continue;
                ComPtr<IMFMediaBuffer> contig;
                if (FAILED(readySample->ConvertToContiguousBuffer(&contig)) || !contig) continue;
                BYTE* ptr = nullptr;
                DWORD len = 0;
                if (SUCCEEDED(contig->Lock(&ptr, nullptr, &len)) && ptr && len > 0)
                {
                    uint32_t durSamples = 1024u;
                    LONGLONG durTicks = 0;
                    if (SUCCEEDED(readySample->GetSampleDuration(&durTicks)) && durTicks > 0)
                    {
                        const int64_t est = std::llround(static_cast<double>(durTicks) * static_cast<double>(sr) / 10'000'000.0);
                        if (est >= 1016 && est <= 1032) durSamples = 1024u;
                        else if (est > 0 && est <= 8192) durSamples = static_cast<uint32_t>(est);
                    }
                    EncodedAacFrame frame{};
                    frame.data.assign(ptr, ptr + len);
                    frame.durationSamples = durSamples;
                    result.frames.push_back(std::move(frame));
                    contig->Unlock();
                }
            }
        };

        encoder->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
        encoder->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);

        const size_t totalFrames = track.FrameCount();
        constexpr size_t kChunkFrames = 4096u;
        size_t pos = 0;
        while (pos < totalFrames)
        {
            if (cancel && cancel->load(std::memory_order_relaxed))
            {
                return {};
            }
            const size_t nFrames = std::min(kChunkFrames, totalFrames - pos);
            const DWORD chunkBytes = static_cast<DWORD>(nFrames * ch * sizeof(int16_t));
            ComPtr<IMFMediaBuffer> inBuf;
            if (FAILED(MFCreateMemoryBuffer(chunkBytes, &inBuf)) || !inBuf)
            {
                throw std::runtime_error("Failed to allocate PCM input buffer for AAC encoder.");
            }
            BYTE* dst = nullptr;
            if (FAILED(inBuf->Lock(&dst, nullptr, nullptr)) || !dst)
            {
                throw std::runtime_error("Failed to lock PCM input buffer for AAC encoder.");
            }
            auto* dst16 = reinterpret_cast<int16_t*>(dst);
            const size_t srcBase = pos * track.channels;
            for (size_t f = 0; f < nFrames; ++f)
            {
                const float l = track.interleavedPcm[srcBase + f * track.channels];
                const float r = (track.channels >= 2u) ? track.interleavedPcm[srcBase + f * track.channels + 1u] : l;
                const int32_t li = static_cast<int32_t>(std::lround(std::clamp(l, -1.0f, 1.0f) * 32767.0f));
                const int32_t ri = static_cast<int32_t>(std::lround(std::clamp(r, -1.0f, 1.0f) * 32767.0f));
                dst16[f * 2u] = static_cast<int16_t>(std::clamp(li, -32768, 32767));
                dst16[f * 2u + 1u] = static_cast<int16_t>(std::clamp(ri, -32768, 32767));
            }
            inBuf->Unlock();
            inBuf->SetCurrentLength(chunkBytes);

            ComPtr<IMFSample> inSample;
            if (FAILED(MFCreateSample(&inSample)) || !inSample)
            {
                throw std::runtime_error("Failed to create IMFSample for AAC encoder.");
            }
            inSample->AddBuffer(inBuf.Get());
            const LONGLONG startTicks = static_cast<LONGLONG>(std::llround(static_cast<double>(pos) * 10'000'000.0 / sr));
            const LONGLONG durTicks = static_cast<LONGLONG>(std::llround(static_cast<double>(nFrames) * 10'000'000.0 / sr));
            inSample->SetSampleTime(startTicks);
            inSample->SetSampleDuration(durTicks);

            for (;;)
            {
                const HRESULT inHr = encoder->ProcessInput(0, inSample.Get(), 0);
                if (inHr == MF_E_NOTACCEPTING)
                {
                    drainOutputs();
                    continue;
                }
                if (FAILED(inHr))
                {
                    throw std::runtime_error("AAC audio encoder failed while processing PCM input.");
                }
                break;
            }
            drainOutputs();
            pos += nFrames;
        }

        encoder->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
        encoder->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0);
        drainOutputs();
        encoder->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);

        if (result.Empty())
        {
            throw std::runtime_error("AAC audio encoder produced no output frames.");
        }
        return result;
#endif
    }
}
