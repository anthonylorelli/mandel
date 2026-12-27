#pragma once

#include "AudioReactivity.h"

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace Fractal
{
    struct DecodedAudioTrack
    {
        uint32_t sampleRate{ 48000 };
        uint16_t channels{ 2 };
        std::vector<float> interleavedPcm; // Stereo interleaved float32 samples in [-1, 1]
        double totalSourceDurationSeconds{ 0.0 };

        size_t FrameCount() const noexcept
        {
            return (channels > 0) ? (interleavedPcm.size() / channels) : 0;
        }

        double DurationSeconds() const noexcept
        {
            return (sampleRate > 0)
                ? (static_cast<double>(FrameCount()) / static_cast<double>(sampleRate))
                : 0.0;
        }

        bool Empty() const noexcept { return interleavedPcm.empty() || sampleRate == 0 || channels == 0; }
    };

    struct MovieAudioFrame
    {
        float phaseOffsetDelta{ 0.0f };
        float frequencyScale{ 1.0f };
        float lightStrengthScale{ 1.0f };
        float lightAzimuthDeltaDeg{ 0.0f };
        double zoomProgress{ 0.0 }; // Monotonic [0.0, 1.0], preserving exact start.zoom -> endZoom
        double juliaOffsetX{ 0.0 };
        double juliaOffsetY{ 0.0 };
    };

    struct EncodedAacFrame
    {
        std::vector<uint8_t> data;
        uint32_t durationSamples{ 1024 };
    };

    struct EncodedAacTrack
    {
        uint32_t sampleRate{ 48000 };
        uint16_t channels{ 2 };
        uint32_t avgBitrate{ 192000 };
        uint32_t maxBitrate{ 192000 };
        std::vector<uint8_t> audioSpecificConfig; // ISO 14496-3 AudioSpecificConfig (e.g. 0x11 0x90)
        std::vector<EncodedAacFrame> frames;

        bool Empty() const noexcept { return frames.empty() || audioSpecificConfig.empty(); }
    };

    // Portable RIFF WAVE PCM helper (16/24/32-bit PCM & 32-bit IEEE float), outputs 48 kHz stereo float.
    DecodedAudioTrack LoadWavPcm(
        const std::wstring& path,
        double startOffsetSeconds = 0.0,
        double maxDurationSeconds = 0.0);

    // Portable 16-bit stereo RIFF WAVE writer (used for deterministic audio pipeline tests).
    void WriteWavPcm(
        const std::wstring& path,
        const DecodedAudioTrack& track);

    // Probes total duration in seconds for an audio file (returns 0.0 if unreadable).
    double ProbeAudioTrackDuration(const std::wstring& path);

    // Decodes an audio file (.mp3, .wav, .m4a, .aac, .flac, .wma, .mp4) to 48 kHz stereo float32 PCM,
    // seeking to startOffsetSeconds and trimming to maxDurationSeconds (with a 50 ms cosine fade-out if trimmed).
    DecodedAudioTrack LoadAudioTrack(
        const std::wstring& path,
        double startOffsetSeconds = 0.0,
        double maxDurationSeconds = 0.0,
        const std::atomic<bool>* cancel = nullptr);

    // Runs AudioSpectrumAnalyzer + AudioModulationEvaluator deterministically across every movie frame.
    std::vector<MovieAudioFrame> BuildMovieAudioTimeline(
        const DecodedAudioTrack& track,
        int fps,
        uint32_t totalVideoFrames,
        const AudioReactivitySettings& settings,
        bool isJulia);

    // Returns true if the system has a usable Windows Media Foundation AAC-LC encoder MFT.
    bool HasAacEncoderMft() noexcept;

    // Builds the 2-byte ISO 14496-3 AAC-LC AudioSpecificConfig for the given sampleRate and channels.
    std::vector<uint8_t> BuildAacLcAudioSpecificConfig(uint32_t sampleRate, uint16_t channels);

    // Encodes 48 kHz stereo float32 PCM into raw AAC-LC frames suitable for ISO BMFF MP4 muxing.
    EncodedAacTrack EncodeStereoPcmToAac(
        const DecodedAudioTrack& track,
        uint32_t bitrateBps = 192000,
        const std::atomic<bool>* cancel = nullptr);
}
