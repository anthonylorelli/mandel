#include "pch.h"
#include "TestHarness.h"
#include "AudioCapture.h"
#include "AudioReactivity.h"
#include "AudioTrack.h"
#include "MoviePlan.h"
#include "MovieZoomPyramid.h"
#include "Mp4Muxer.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <vector>

using namespace Fractal;

namespace
{
    constexpr double kTwoPi = 6.283185307179586476925286766559;

    std::vector<float> MakeSine(double freqHz, uint32_t sampleRate, size_t count, float amplitude = 0.8f)
    {
        std::vector<float> out(count);
        for (size_t i = 0; i < count; ++i)
        {
            out[i] = amplitude * static_cast<float>(std::sin(kTwoPi * freqHz * static_cast<double>(i) / static_cast<double>(sampleRate)));
        }
        return out;
    }

    DecodedAudioTrack MakeKickTrack(double seconds, uint32_t sampleRate = 48000, double bpm = 120.0)
    {
        DecodedAudioTrack track;
        track.sampleRate = sampleRate;
        track.channels = 2;
        const size_t totalFrames = static_cast<size_t>(std::llround(seconds * static_cast<double>(sampleRate)));
        track.interleavedPcm.assign(totalFrames * 2, 0.0f);
        track.totalSourceDurationSeconds = seconds;

        const double beatPeriod = 60.0 / bpm;
        for (size_t i = 0; i < totalFrames; ++i)
        {
            const double t = static_cast<double>(i) / static_cast<double>(sampleRate);
            const double inBeat = std::fmod(t, beatPeriod);
            // Punchy 65 Hz kick burst lasting 80 ms on each beat + gentle 1.2 kHz harmonic shimmer
            float s = 0.0f;
            if (inBeat < 0.085)
            {
                const double env = std::exp(-inBeat * 28.0);
                s += static_cast<float>(0.85 * env * std::sin(kTwoPi * 65.0 * inBeat));
            }
            s += static_cast<float>(0.08 * std::sin(kTwoPi * 1200.0 * t));
            track.interleavedPcm[i * 2] = s;
            track.interleavedPcm[i * 2 + 1] = s;
        }
        return track;
    }

    struct ScopedTempDir
    {
        std::filesystem::path dir;
        ScopedTempDir()
        {
            static std::atomic<uint64_t> seq{};
            dir = std::filesystem::temp_directory_path() /
                (L"fractal-audio-test-" + std::to_wstring(++seq));
            std::error_code ec;
            std::filesystem::create_directories(dir, ec);
        }
        ~ScopedTempDir()
        {
            std::error_code ec;
            std::filesystem::remove_all(dir, ec);
        }
    };

    uint32_t ReadBe32(const std::vector<uint8_t>& b, size_t at)
    {
        ASSERT_LE(at + 4, b.size());
        return (static_cast<uint32_t>(b[at]) << 24) |
               (static_cast<uint32_t>(b[at + 1]) << 16) |
               (static_cast<uint32_t>(b[at + 2]) << 8) |
               static_cast<uint32_t>(b[at + 3]);
    }
}

TEST_CASE(AudioReactivity, FftSeparatesBassMidAndTreblePureTones)
{
    constexpr uint32_t sr = 48000;
    constexpr double dt = 1.0 / 60.0;
    constexpr size_t hop = 800; // 48000 / 60

    auto measureTone = [&](double freqHz) -> AudioFrameMetrics
    {
        AudioSpectrumAnalyzer analyzer;
        const auto pcm = MakeSine(freqHz, sr, sr / 2, 0.7f);
        AudioFrameMetrics m{};
        for (size_t pos = 0; pos + hop <= pcm.size(); pos += hop)
        {
            analyzer.PushSamples(pcm.data() + pos, hop, sr);
            m = analyzer.Analyze(dt, 0.15f);
        }
        return m;
    };

    const AudioFrameMetrics bassTone = measureTone(60.0);
    ASSERT_FALSE(bassTone.silent);
    ASSERT_GT(bassTone.bass, 0.35f);
    ASSERT_GT(bassTone.bass, bassTone.mid * 2.5f);
    ASSERT_GT(bassTone.bass, bassTone.treble * 2.5f);

    const AudioFrameMetrics midTone = measureTone(1000.0);
    ASSERT_FALSE(midTone.silent);
    ASSERT_GT(midTone.mid, 0.35f);
    ASSERT_GT(midTone.mid, midTone.bass * 2.5f);
    ASSERT_GT(midTone.mid, midTone.treble * 2.5f);

    const AudioFrameMetrics trebleTone = measureTone(6000.0);
    ASSERT_FALSE(trebleTone.silent);
    ASSERT_GT(trebleTone.treble, 0.35f);
    ASSERT_GT(trebleTone.treble, trebleTone.bass * 2.5f);
    ASSERT_GT(trebleTone.treble, trebleTone.mid * 2.5f);
}

TEST_CASE(AudioReactivity, SilenceGateSuppressesNoiseAndDecaysToZero)
{
    constexpr uint32_t sr = 48000;
    constexpr double dt = 1.0 / 60.0;
    constexpr size_t hop = 800;

    AudioSpectrumAnalyzer analyzer;
    // Feed loud tone first to charge smoothing & peak hold
    const auto loud = MakeSine(80.0, sr, sr / 4, 0.8f);
    AudioFrameMetrics m{};
    for (size_t pos = 0; pos + hop <= loud.size(); pos += hop)
    {
        analyzer.PushSamples(loud.data() + pos, hop, sr);
        m = analyzer.Analyze(dt, 0.35f);
    }
    ASSERT_FALSE(m.silent);
    ASSERT_GT(m.bass, 0.3f);

    // Feed sub-noise-floor audio (-80 dBFS = 1e-4) for ~2 seconds
    const auto whisper = MakeSine(80.0, sr, sr * 2, 1e-4f);
    for (size_t pos = 0; pos + hop <= whisper.size(); pos += hop)
    {
        analyzer.PushSamples(whisper.data() + pos, hop, sr);
        m = analyzer.Analyze(dt, 0.35f);
    }
    ASSERT_TRUE(m.silent);
    ASSERT_LT(m.bass, 0.01f);
    ASSERT_LT(m.mid, 0.01f);
    ASSERT_LT(m.treble, 0.01f);
    ASSERT_LT(m.rms, 0.01f);
    ASSERT_LT(m.beat, 0.01f);
    for (float bar : m.spectrum)
    {
        ASSERT_LT(bar, 0.01f);
    }
}

TEST_CASE(AudioReactivity, BeatDetectorFiresOnKickCadenceAndRespectsCooldown)
{
    constexpr uint32_t sr = 48000;
    constexpr double dt = 1.0 / 60.0;
    constexpr size_t hop = 800;

    const auto track = MakeKickTrack(3.0, sr, 120.0); // 6 kicks over 3 seconds (500 ms apart)
    std::vector<float> mono(track.FrameCount());
    for (size_t i = 0; i < mono.size(); ++i)
    {
        mono[i] = 0.5f * (track.interleavedPcm[i * 2] + track.interleavedPcm[i * 2 + 1]);
    }

    AudioSpectrumAnalyzer analyzer;
    int beatTriggers = 0;
    double lastTriggerTime = -10.0;
    double minGap = 10.0;

    for (size_t frame = 0; (frame + 1) * hop <= mono.size(); ++frame)
    {
        analyzer.PushSamples(mono.data() + frame * hop, hop, sr);
        const AudioFrameMetrics m = analyzer.Analyze(dt, 0.30f);
        if (m.beatTriggered)
        {
            const double t = static_cast<double>(frame) * dt;
            if (beatTriggers > 0)
            {
                minGap = std::min(minGap, t - lastTriggerTime);
            }
            lastTriggerTime = t;
            ++beatTriggers;
        }
    }

    ASSERT_GE(beatTriggers, 3);
    ASSERT_LE(beatTriggers, 8);
    // Cooldown is 140 ms; consecutive triggers must respect it (allowing minor discrete-frame quant)
    ASSERT_GE(minGap, 0.13);
}

TEST_CASE(AudioReactivity, PresetsAndSanitizationStayWithinSafeBounds)
{
    for (AudioReactivityPreset preset : GetAllAudioReactivityPresets())
    {
        const wchar_t* name = GetAudioPresetName(preset);
        const char* token = GetAudioPresetToken(preset);
        ASSERT_TRUE(name != nullptr && name[0] != L'\0');
        ASSERT_TRUE(token != nullptr && token[0] != '\0');

        AudioReactivityPreset parsed{};
        ASSERT_TRUE(TryParseAudioPreset(std::string_view(token), parsed));
        ASSERT_TRUE(parsed == preset);

        AudioReactivitySettings s = AudioReactivitySettings::FromPreset(preset);
        ASSERT_GE(s.sensitivity, AudioReactivitySettings::MinSensitivity);
        ASSERT_LE(s.sensitivity, AudioReactivitySettings::MaxSensitivity);
        ASSERT_GE(s.smoothing, AudioReactivitySettings::MinSmoothing);
        ASSERT_LE(s.smoothing, AudioReactivitySettings::MaxSmoothing);
        ASSERT_GE(s.phaseAmount, 0.0f);
        ASSERT_LE(s.phaseAmount, 1.0f);
        ASSERT_GE(s.zoomSurgeAmount, 0.0f);
        ASSERT_LE(s.zoomSurgeAmount, 1.0f);
    }

    // Corrupt / NaN / out-of-range inputs must sanitize cleanly
    AudioReactivitySettings bad;
    bad.sensitivity = std::numeric_limits<float>::quiet_NaN();
    bad.smoothing = 99.0f;
    bad.phaseAmount = -5.0f;
    bad.frequencyAmount = std::numeric_limits<float>::infinity();
    bad.lightingStrengthAmount = 2.5f;
    bad.lightingAzimuthAmount = -1.0f;
    bad.zoomSurgeAmount = 4.0f;
    bad.juliaAmount = std::numeric_limits<float>::quiet_NaN();
    bad.Sanitize();

    ASSERT_TRUE(std::isfinite(bad.sensitivity));
    ASSERT_GE(bad.sensitivity, AudioReactivitySettings::MinSensitivity);
    ASSERT_LE(bad.sensitivity, AudioReactivitySettings::MaxSensitivity);
    ASSERT_LE(bad.smoothing, AudioReactivitySettings::MaxSmoothing);
    ASSERT_EQ(0.0f, bad.phaseAmount);
    ASSERT_GE(bad.frequencyAmount, 0.0f);
    ASSERT_LE(bad.frequencyAmount, 1.0f);
    ASSERT_EQ(1.0f, bad.lightingStrengthAmount);
    ASSERT_EQ(0.0f, bad.lightingAzimuthAmount);
    ASSERT_EQ(1.0f, bad.zoomSurgeAmount);
    ASSERT_GE(bad.juliaAmount, 0.0f);
    ASSERT_LE(bad.juliaAmount, 1.0f);
}

TEST_CASE(AudioReactivity, ModulationAndPaletteOverlayAreBoundedAndNonDestructive)
{
    AudioModulationEvaluator eval;
    AudioReactivitySettings settings = AudioReactivitySettings::FromPreset(AudioReactivityPreset::BeatPulse);
    settings.sensitivity = 3.0f; // Max sensitivity stress test
    settings.juliaAmount = 1.0f;

    AudioFrameMetrics loud{};
    loud.bass = 1.0f;
    loud.mid = 1.0f;
    loud.treble = 1.0f;
    loud.rms = 1.0f;
    loud.beat = 1.0f;
    loud.beatTriggered = true;
    loud.silent = false;

    AudioModulationState mod{};
    for (int i = 0; i < 60; ++i)
    {
        mod = eval.Step(loud, settings, 1.0 / 60.0);
        ASSERT_TRUE(std::isfinite(mod.phaseDelta));
        ASSERT_GE(mod.phaseDelta, 0.0f);
        ASSERT_LT(mod.phaseDelta, 1.0f);
        ASSERT_GE(mod.frequencyScale, 0.25f);
        ASSERT_LE(mod.frequencyScale, 2.5f);
        ASSERT_GE(mod.lightStrengthScale, 0.2f);
        ASSERT_LE(mod.lightStrengthScale, 2.5f);
        ASSERT_GE(mod.lightAzimuthDeltaDeg, 0.0f);
        ASSERT_LT(mod.lightAzimuthDeltaDeg, 360.0f);
        ASSERT_GE(mod.zoomSpeedMultiplier, 0.5);
        ASSERT_LE(mod.zoomSpeedMultiplier, 4.0);
        ASSERT_LE(std::hypot(mod.juliaOffsetX, mod.juliaOffsetY), 0.16);
    }

    PaletteSettings base;
    base.frequency = 1.8f;
    base.phaseOffset = 0.25f;
    base.lighting.enabled = true;
    base.lighting.strength = 1.1f;
    base.lighting.azimuthDeg = 120.0f;
    const PaletteSettings snapshotBefore = base;

    const PaletteSettings modulated = ApplyAudioModulationToPalette(base, mod);
    // Base is untouched (passed by const ref, double-check values)
    ASSERT_EQ(snapshotBefore.frequency, base.frequency);
    ASSERT_EQ(snapshotBefore.phaseOffset, base.phaseOffset);
    ASSERT_EQ(snapshotBefore.lighting.strength, base.lighting.strength);
    ASSERT_EQ(snapshotBefore.lighting.azimuthDeg, base.lighting.azimuthDeg);

    // Modulated stays within valid ApplyAudioModulationToPalette clamps (frequency <= 5.0f)
    ASSERT_GE(modulated.frequency, 0.0005f);
    ASSERT_LE(modulated.frequency, 5.0f);
    ASSERT_GE(modulated.phaseOffset, 0.0f);
    ASSERT_LT(modulated.phaseOffset, 1.0f);
    ASSERT_GE(modulated.lighting.strength, 0.1f);
    ASSERT_LE(modulated.lighting.strength, 2.5f);
    ASSERT_GE(modulated.lighting.azimuthDeg, 0.0f);
    ASSERT_LT(modulated.lighting.azimuthDeg, 360.0f);
}

TEST_CASE(AudioReactivity, SpectrumRasterizerHandlesEdgeSizesAndDrawsBars)
{
    ColorTheme theme;
    theme.SetPreset(PresetTheme::ElectricBlue);

    AudioFrameMetrics silent{};
    std::vector<uint32_t> buf(256 * 44, 0xDEADBEEFu);
    // Edge case: zero/negative dimensions must not crash or touch memory
    RenderSpectrumBarsBgra(silent, theme, 0.0f, false, nullptr, 256, 44, true);
    RenderSpectrumBarsBgra(silent, theme, 0.0f, false, buf.data(), 0, 44, true);
    RenderSpectrumBarsBgra(silent, theme, 0.0f, false, buf.data(), 256, 0, true);

    RenderSpectrumBarsBgra(silent, theme, 0.0f, false, buf.data(), 256, 44, true);
    const size_t silentLit = static_cast<size_t>(std::count_if(buf.begin(), buf.end(), [](uint32_t px)
    {
        return (px >> 24) > 80u;
    }));

    AudioFrameMetrics active{};
    active.silent = false;
    active.beat = 0.85f;
    for (size_t i = 0; i < AudioFrameMetrics::kSpectrumBars; ++i)
    {
        active.spectrum[i] = 0.75f;
        active.peakHold[i] = 0.90f;
    }
    RenderSpectrumBarsBgra(active, theme, 0.25f, false, buf.data(), 256, 44, true);
    const size_t activeLit = static_cast<size_t>(std::count_if(buf.begin(), buf.end(), [](uint32_t px)
    {
        return (px >> 24) > 120u;
    }));
    ASSERT_GT(activeLit, silentLit + 500u);
}

TEST_CASE(AudioReactivity, WavRoundTripAndTimelineDeterminismPreserveZoomEndpoints)
{
    ScopedTempDir tmp;
    const std::wstring wavPath = (tmp.dir / L"kick.wav").wstring();
    const DecodedAudioTrack generated = MakeKickTrack(2.0, 48000, 120.0);
    WriteWavPcm(wavPath, generated);

    // Probe and load back
    const double probed = ProbeAudioTrackDuration(wavPath);
    ASSERT_NEAR(2.0, probed, 0.05);

    const DecodedAudioTrack loaded = LoadWavPcm(wavPath, 0.0, 2.0);
    ASSERT_EQ(48000u, loaded.sampleRate);
    ASSERT_EQ(2u, loaded.channels);
    ASSERT_NEAR(2.0, loaded.DurationSeconds(), 0.02);

    // Verify trimmed offset + fade-out works cleanly
    const DecodedAudioTrack trimmed = LoadWavPcm(wavPath, 0.5, 1.0);
    ASSERT_NEAR(1.0, trimmed.DurationSeconds(), 0.02);
    // Last sample of trimmed track should be faded near zero
    ASSERT_LT(std::abs(trimmed.interleavedPcm.back()), 0.05f);

    // Verify short track requested for a longer movie duration is zero-padded with trailing silence
    const DecodedAudioTrack padded = LoadWavPcm(wavPath, 0.0, 3.0);
    ASSERT_NEAR(3.0, padded.DurationSeconds(), 0.01);
    ASSERT_NEAR(2.0, padded.totalSourceDurationSeconds, 0.02);
    // Tail samples in the final 0.5 seconds must be exact zero silence
    const size_t tailStart = static_cast<size_t>(48000 * 2.5) * 2u;
    ASSERT_LT(tailStart, padded.interleavedPcm.size());
    for (size_t i = tailStart; i < padded.interleavedPcm.size(); ++i)
    {
        ASSERT_EQ(0.0f, padded.interleavedPcm[i]);
    }

    // Build movie audio timeline twice -> must be bit-identical
    const AudioReactivitySettings settings = AudioReactivitySettings::FromPreset(AudioReactivityPreset::BeatPulse);
    const auto timelineA = BuildMovieAudioTimeline(loaded, 24, 48, settings, false);
    const auto timelineB = BuildMovieAudioTimeline(loaded, 24, 48, settings, false);
    ASSERT_EQ(48u, timelineA.size());
    ASSERT_EQ(timelineA.size(), timelineB.size());

    for (size_t i = 0; i < timelineA.size(); ++i)
    {
        ASSERT_EQ(timelineA[i].phaseOffsetDelta, timelineB[i].phaseOffsetDelta);
        ASSERT_EQ(timelineA[i].frequencyScale, timelineB[i].frequencyScale);
        ASSERT_EQ(timelineA[i].lightStrengthScale, timelineB[i].lightStrengthScale);
        ASSERT_EQ(timelineA[i].lightAzimuthDeltaDeg, timelineB[i].lightAzimuthDeltaDeg);
        ASSERT_EQ(timelineA[i].zoomProgress, timelineB[i].zoomProgress);
        if (i > 0)
        {
            ASSERT_GE(timelineA[i].zoomProgress, timelineA[i - 1].zoomProgress);
        }
    }
    ASSERT_NEAR(0.0, timelineA.front().zoomProgress, 1e-12);
    ASSERT_NEAR(1.0, timelineA.back().zoomProgress, 1e-12);

    // Verify MoviePlan uses timeline for zoom endpoints, palette modulation, and zoom pyramid gating
    MoviePlan plan;
    plan.width = 64;
    plan.height = 48;
    plan.fps = 24;
    plan.seconds = 2;
    plan.start.SetCenter(-0.75, 0.0);
    plan.start.zoom = 1.0;
    plan.targetX = BigFloat(-0.74);
    plan.targetY = BigFloat(0.1);
    plan.endZoom = 64.0;
    plan.audioPath = wavPath;
    plan.audioReactEnabled = true;
    plan.audioMuxEnabled = true;
    plan.audioReactivity = settings;
    plan.Validate();
    plan.SetPreparedAudioTimeline(timelineA);

    ASSERT_NEAR(plan.start.zoom, plan.ZoomAt(0.0), 1e-12);
    ASSERT_NEAR(plan.endZoom, plan.ZoomAt(static_cast<double>(plan.FrameCount() - 1)), 1e-9);

    // EffectivePaletteAt must reflect non-zero phase modulation on an active beat track
    bool anyPhaseChanged = false;
    for (uint32_t f = 0; f < plan.FrameCount(); ++f)
    {
        const PaletteSettings eff = plan.EffectivePaletteAt(static_cast<double>(f));
        if (std::abs(eff.phaseOffset - plan.palette.phaseOffset) > 1e-3f)
        {
            anyPhaseChanged = true;
            break;
        }
    }
    ASSERT_TRUE(anyPhaseChanged);

    // Zoom pyramid must be disabled when audio modulates palette/lighting, but enabled when soundtrack-only
    const auto pyrReactive = PlanZoomKeyframes(plan);
    ASSERT_FALSE(pyrReactive.enabled);

    MoviePlan soundtrackOnly = plan;
    soundtrackOnly.audioReactEnabled = false;
    const auto pyrMuxOnly = PlanZoomKeyframes(soundtrackOnly);
    ASSERT_TRUE(pyrMuxOnly.enabled);
}

TEST_CASE(AudioReactivity, Mp4MuxerWritesValidAacTrackBoxesAndConfig)
{
    const auto asc = BuildAacLcAudioSpecificConfig(48000, 2);
    ASSERT_EQ(2u, asc.size());
    // AAC-LC (objectType=2), 48 kHz (freqIdx=3), stereo (ch=2) -> 0x11 0x90
    ASSERT_EQ(0x11u, static_cast<unsigned>(asc[0]));
    ASSERT_EQ(0x90u, static_cast<unsigned>(asc[1]));

    ScopedTempDir tmp;
    const std::wstring mp4Path = (tmp.dir / L"mux_audio.mp4").wstring();

    detail::Mp4FileWriter mux;
    mux.Open(mp4Path, MovieCodec::H264);

    // Write 2 dummy H.264 samples and 3 dummy AAC frames
    const std::vector<uint8_t> vidSample = { 0x00, 0x00, 0x00, 0x04, 0x65, 0x88, 0x84, 0x21 };
    const std::vector<uint8_t> aacFrame = { 0x21, 0x10, 0x04, 0x60, 0x8C, 0x1C };
    mux.WriteSample(vidSample.data(), vidSample.size(), 0, true);
    mux.WriteSample(vidSample.data(), vidSample.size(), 0, false);
    mux.WriteAudioSample(aacFrame.data(), aacFrame.size(), 1024);
    mux.WriteAudioSample(aacFrame.data(), aacFrame.size(), 1024);
    mux.WriteAudioSample(aacFrame.data(), aacFrame.size(), 1024);
    ASSERT_EQ(2u, mux.SampleCount());
    ASSERT_EQ(3u, mux.AudioSampleCount());

    detail::Mp4AudioConfig audioCfg;
    audioCfg.sampleRate = 48000;
    audioCfg.channels = 2;
    audioCfg.avgBitrate = 192000;
    audioCfg.maxBitrate = 192000;
    audioCfg.audioSpecificConfig = asc;

    const std::vector<uint8_t> fakeSps = { 0x67, 0x64, 0x00, 0x1F, 0xAC, 0xD9 };
    const std::vector<uint8_t> fakePps = { 0x68, 0xEE, 0x3C, 0x80 };
    mux.Finalize(64, 48, 24, MovieCodec::H264, {}, fakeSps, fakePps, &audioCfg);

    std::ifstream in(std::filesystem::path(mp4Path), std::ios::binary);
    const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    ASSERT_GT(bytes.size(), 256u);

    auto findTag = [&](const char* tag, size_t from = 0) -> size_t
    {
        if (from >= bytes.size()) return std::string::npos;
        const auto it = std::search(bytes.begin() + static_cast<ptrdiff_t>(from), bytes.end(), tag, tag + 4);
        return (it == bytes.end()) ? std::string::npos : static_cast<size_t>(it - bytes.begin());
    };

    ASSERT_NE(std::string::npos, findTag("mvhd"));
    ASSERT_NE(std::string::npos, findTag("vide"));
    ASSERT_NE(std::string::npos, findTag("soun"));
    ASSERT_NE(std::string::npos, findTag("smhd"));
    ASSERT_NE(std::string::npos, findTag("mp4a"));
    ASSERT_NE(std::string::npos, findTag("esds"));

    // Verify mvhd next_track_ID == 3 (track 1 = video, track 2 = audio)
    const size_t mvhdPos = findTag("mvhd");
    const uint32_t mvhdSize = ReadBe32(bytes, mvhdPos - 4);
    ASSERT_LE(mvhdPos - 4 + mvhdSize, bytes.size());
    const uint32_t nextTrackId = ReadBe32(bytes, mvhdPos - 4 + mvhdSize - 4);
    ASSERT_EQ(3u, nextTrackId);

    // Locate Track 2 (second "trak" box) and verify tkhd, stts, stsz, co64, and esds
    const size_t trak1Pos = findTag("trak");
    ASSERT_NE(std::string::npos, trak1Pos);
    const size_t trak2Pos = findTag("trak", trak1Pos + 4);
    ASSERT_NE(std::string::npos, trak2Pos);

    // Track 2 tkhd: version=0, track_ID=2 at offset +16 from "tkhd", volume=0x0100 at offset +40 from "tkhd"
    const size_t tkhd2Pos = findTag("tkhd", trak2Pos);
    ASSERT_NE(std::string::npos, tkhd2Pos);
    ASSERT_EQ(2u, ReadBe32(bytes, tkhd2Pos + 16));
    const uint16_t tkhd2Volume = static_cast<uint16_t>((static_cast<uint16_t>(bytes[tkhd2Pos + 40]) << 8) | bytes[tkhd2Pos + 41]);
    ASSERT_EQ(0x0100u, static_cast<unsigned>(tkhd2Volume));

    // Track 2 esds payload embeds the AudioSpecificConfig bytes (0x11, 0x90)
    const size_t esdsPos = findTag("esds", trak2Pos);
    ASSERT_NE(std::string::npos, esdsPos);
    const auto ascIt = std::search(bytes.begin() + static_cast<ptrdiff_t>(esdsPos), bytes.end(), asc.begin(), asc.end());
    ASSERT_TRUE(ascIt != bytes.end());

    // Track 2 stts: entry_count == 1, sample_count == 3, sample_delta == 1024
    const size_t stts2Pos = findTag("stts", trak2Pos);
    ASSERT_NE(std::string::npos, stts2Pos);
    ASSERT_EQ(1u, ReadBe32(bytes, stts2Pos + 8));
    ASSERT_EQ(3u, ReadBe32(bytes, stts2Pos + 12));
    ASSERT_EQ(1024u, ReadBe32(bytes, stts2Pos + 16));

    // Track 2 stsz: sample_count == 3, each size == aacFrame.size()
    const size_t stsz2Pos = findTag("stsz", trak2Pos);
    ASSERT_NE(std::string::npos, stsz2Pos);
    ASSERT_EQ(3u, ReadBe32(bytes, stsz2Pos + 12));
    for (size_t i = 0; i < 3; ++i)
    {
        ASSERT_EQ(static_cast<uint32_t>(aacFrame.size()), ReadBe32(bytes, stsz2Pos + 16 + i * 4));
    }

    // Track 2 co64: entry_count == 3, each 64-bit offset points directly to written AAC frame bytes
    const size_t co642Pos = findTag("co64", trak2Pos);
    ASSERT_NE(std::string::npos, co642Pos);
    ASSERT_EQ(3u, ReadBe32(bytes, co642Pos + 8));
    for (size_t i = 0; i < 3; ++i)
    {
        const uint64_t off = (static_cast<uint64_t>(ReadBe32(bytes, co642Pos + 12 + i * 8)) << 32) |
                             static_cast<uint64_t>(ReadBe32(bytes, co642Pos + 16 + i * 8));
        ASSERT_LE(off + aacFrame.size(), bytes.size());
        ASSERT_TRUE(std::memcmp(bytes.data() + off, aacFrame.data(), aacFrame.size()) == 0);
    }

    // Regression guarantee: single-track video-only MP4 keeps next_track_ID == 2 and emits no audio boxes
    const std::wstring videoOnlyPath = (tmp.dir / L"mux_video_only.mp4").wstring();
    detail::Mp4FileWriter videoMux;
    videoMux.Open(videoOnlyPath, MovieCodec::H264);
    videoMux.WriteSample(vidSample.data(), vidSample.size(), 0, true);
    videoMux.Finalize(64, 48, 24, MovieCodec::H264, {}, fakeSps, fakePps, nullptr);
    std::ifstream inVid(std::filesystem::path(videoOnlyPath), std::ios::binary);
    const std::vector<uint8_t> vidBytes((std::istreambuf_iterator<char>(inVid)), std::istreambuf_iterator<char>());
    const auto vidMvhd = std::search(vidBytes.begin(), vidBytes.end(), "mvhd", "mvhd" + 4);
    ASSERT_TRUE(vidMvhd != vidBytes.end());
    const size_t vidMvhdPos = static_cast<size_t>(vidMvhd - vidBytes.begin());
    const uint32_t vidMvhdSize = ReadBe32(vidBytes, vidMvhdPos - 4);
    ASSERT_EQ(2u, ReadBe32(vidBytes, vidMvhdPos - 4 + vidMvhdSize - 4));
    ASSERT_TRUE(std::search(vidBytes.begin(), vidBytes.end(), "soun", "soun" + 4) == vidBytes.end());
    ASSERT_TRUE(std::search(vidBytes.begin(), vidBytes.end(), "mp4a", "mp4a" + 4) == vidBytes.end());
}

#ifdef _WIN32
TEST_CASE(AudioReactivity, EnumerateAudioSourcesIsSafeOnHeadlessSystems)
{
    const auto sources = EnumerateAudioSources();
    ASSERT_FALSE(sources.empty());
    ASSERT_TRUE(sources.front().isDefault);
    ASSERT_TRUE(sources.front().isLoopback);
    ASSERT_TRUE(sources.front().id.empty());
    ASSERT_FALSE(sources.front().displayName.empty());
}
#endif
