#pragma once
#include "AudioReactivity.h"
#include "AudioTrack.h"
#include "FractalEngine.h"
#include "PaletteSettings.h"
#include "MovieWriter.h"
#include <array>
#include <atomic>
#include <cmath>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

namespace Fractal
{
    struct MovieResolution { int width, height; const wchar_t* label; };
    inline constexpr std::array<MovieResolution, 5> MovieResolutions{{
        {1280, 720, L"720p - 1280 x 720"}, {1920, 1080, L"1080p - 1920 x 1080"},
        {2560, 1440, L"1440p - 2560 x 1440"}, {3840, 2160, L"4K UHD - 3840 x 2160"},
        {7680, 4320, L"8K UHD - 7680 x 4320"} }};
    struct MovieCodecOption { MovieCodec codec; const wchar_t* label; };
    inline constexpr std::array<MovieCodecOption, 2> MovieCodecs{{
        {MovieCodec::H264, L"H.264 / AVC (Hardware MP4)"},
        {MovieCodec::Hevc, L"HEVC / H.265 (Hardware MP4)"} }};
    inline constexpr std::array<int, 6> MovieFrameRates{24, 25, 30, 48, 50, 60};
    inline constexpr double MinMovieZoomSpeed = 0.2;
    inline constexpr double MaxMovieZoomSpeed = 5.0;
    inline constexpr float MinMovieCycleSpeed = -5.0f;
    inline constexpr float MaxMovieCycleSpeed = 5.0f;

    struct MoviePlan
    {
        FractalConfig start;
        BigFloat targetX, targetY;
        double endZoom{1000.0};
        int width{1920}, height{1080}, fps{30}, seconds{30};
        MovieCodec codec{MovieCodec::H264};
        PaletteSettings palette{};
        float cycleSpeed{0.0f};
        bool motionSmoothing{true};
        bool autoRetarget{};
        bool useGpu{true};
        bool autoScaleIterations{};
        int baseIterations{500};
        uint64_t targetSeed{1};

        // Optional audio soundtrack & deterministic audio-reactive timeline settings
        std::wstring audioPath;
        double audioStartOffsetSeconds{0.0};
        bool audioReactEnabled{true};
        bool audioMuxEnabled{true};
        AudioReactivitySettings audioReactivity{};

        static double EndZoomForSpeed(double startZoom, bool zoomIn, double speed, int seconds)
        {
            if (!std::isfinite(startZoom) || startZoom < FractalEngine::MinZoom || startZoom > FractalEngine::MaxZoom ||
                !std::isfinite(speed) || speed < MinMovieZoomSpeed || speed > MaxMovieZoomSpeed || seconds < 1 || seconds > 3600)
                throw std::invalid_argument("Invalid movie duration or zoom speed.");
            const double octaves = (zoomIn ? 1.0 : -1.0) * speed * seconds;
            if (octaves >= std::log2(FractalEngine::MaxZoom / startZoom)) return FractalEngine::MaxZoom;
            if (octaves <= std::log2(FractalEngine::MinZoom / startZoom)) return FractalEngine::MinZoom;
            return std::clamp(startZoom * std::exp2(octaves), FractalEngine::MinZoom, FractalEngine::MaxZoom);
        }

        void SetZoomMotion(bool zoomIn, double speed)
        {
            endZoom = EndZoomForSpeed(start.zoom, zoomIn, speed, seconds);
        }

        bool HasAudioTrack() const noexcept { return !audioPath.empty(); }
        bool HasAudioColorOrJuliaModulation() const noexcept
        {
            if ((!HasAudioTrack() && m_audioFrames.empty()) || !audioReactEnabled) return false;
            return audioReactivity.HasPaletteOrLightingModulation() ||
                   (start.juliaSet && audioReactivity.juliaAmount > 1e-4f);
        }

        // Prepared once on the export worker. CameraAt remains a pure lookup for all
        // render bands, shutter samples, and out-of-order frame requests afterwards.
        struct AutoTarget
        {
            double progress{};
            BigFloat x, y, velocityX, velocityY, targetX, targetY;
        };
        bool PrepareAutoTargets(const std::atomic<bool>& cancel);
        const std::vector<AutoTarget>& AutoTargets() const { return m_autoTargets; }

        bool PrepareAudioTimeline(const std::atomic<bool>& cancel, DecodedAudioTrack* outDecodedTrack = nullptr);
        void SetPreparedAudioTimeline(std::vector<MovieAudioFrame> frames) { m_audioFrames = std::move(frames); }
        const std::vector<MovieAudioFrame>& AudioTimeline() const noexcept { return m_audioFrames; }

        uint32_t FrameCount() const { return static_cast<uint32_t>(static_cast<uint64_t>(fps) * seconds); }

        MovieAudioFrame SampleAudioFrameAt(double frameIndex) const noexcept
        {
            MovieAudioFrame out{};
            const uint32_t count = FrameCount();
            out.zoomProgress = (count <= 1) ? 0.0 : std::clamp(frameIndex / (count - 1.0), 0.0, 1.0);
            if (!audioReactEnabled || m_audioFrames.empty()) return out;
            if (m_audioFrames.size() == 1) return m_audioFrames[0];

            const double clamped = std::clamp(frameIndex, 0.0, static_cast<double>(m_audioFrames.size() - 1));
            const size_t i0 = static_cast<size_t>(std::floor(clamped));
            const size_t i1 = std::min(m_audioFrames.size() - 1, i0 + 1);
            const double frac = clamped - static_cast<double>(i0);
            const auto& a = m_audioFrames[i0];
            const auto& b = m_audioFrames[i1];

            auto lerpWrap = [frac](float v0, float v1, float period) noexcept -> float
            {
                double d = static_cast<double>(v1) - static_cast<double>(v0);
                const double half = 0.5 * static_cast<double>(period);
                if (d > half) d -= period;
                else if (d < -half) d += period;
                double v = std::fmod(static_cast<double>(v0) + d * frac, static_cast<double>(period));
                if (v < 0.0) v += period;
                return static_cast<float>(v);
            };

            out.phaseOffsetDelta = lerpWrap(a.phaseOffsetDelta, b.phaseOffsetDelta, 1.0f);
            out.frequencyScale = static_cast<float>(a.frequencyScale + (b.frequencyScale - a.frequencyScale) * frac);
            out.lightStrengthScale = static_cast<float>(a.lightStrengthScale + (b.lightStrengthScale - a.lightStrengthScale) * frac);
            out.lightAzimuthDeltaDeg = lerpWrap(a.lightAzimuthDeltaDeg, b.lightAzimuthDeltaDeg, 360.0f);
            out.zoomProgress = a.zoomProgress + (b.zoomProgress - a.zoomProgress) * frac;
            out.juliaOffsetX = a.juliaOffsetX + (b.juliaOffsetX - a.juliaOffsetX) * frac;
            out.juliaOffsetY = a.juliaOffsetY + (b.juliaOffsetY - a.juliaOffsetY) * frac;
            return out;
        }

        double ProgressAt(double frameIndex) const noexcept
        {
            const uint32_t count = FrameCount();
            if (count <= 1) return 0.0;
            if (audioReactEnabled && !m_audioFrames.empty() && audioReactivity.zoomSurgeAmount > 1e-4f)
            {
                return std::clamp(SampleAudioFrameAt(frameIndex).zoomProgress, 0.0, 1.0);
            }
            return std::clamp(frameIndex / (count - 1.0), 0.0, 1.0);
        }

        double ZoomAt(double frameIndex) const noexcept
        {
            const uint32_t count = FrameCount();
            if (count <= 1) return start.zoom;
            const double t = ProgressAt(frameIndex);
            if (t <= 0.0) return start.zoom;
            if (t >= 1.0) return endZoom;
            const double range = std::log(endZoom) - std::log(start.zoom);
            return std::exp(std::log(start.zoom) + range * t);
        }

        float PhaseAt(double frameIndex) const noexcept
        {
            double shifted = static_cast<double>(palette.phaseOffset);
            if (cycleSpeed != 0.0f && fps > 0)
            {
                shifted += (frameIndex / static_cast<double>(fps)) * static_cast<double>(cycleSpeed);
            }
            if (audioReactEnabled && !m_audioFrames.empty())
            {
                shifted += static_cast<double>(SampleAudioFrameAt(frameIndex).phaseOffsetDelta);
            }
            const double wrapped = shifted - std::floor(shifted);
            const float result = static_cast<float>(wrapped);
            return (result >= 1.0f) ? 0.0f : result;
        }

        PaletteSettings EffectivePaletteAt(double frameIndex) const
        {
            PaletteSettings out = palette;
            out.phaseOffset = PhaseAt(frameIndex);
            if (audioReactEnabled && !m_audioFrames.empty())
            {
                const auto af = SampleAudioFrameAt(frameIndex);
                AudioModulationState mod{};
                mod.phaseDelta = 0.0f; // Already incorporated into out.phaseOffset above
                mod.frequencyScale = af.frequencyScale;
                mod.lightStrengthScale = af.lightStrengthScale;
                mod.lightAzimuthDeltaDeg = af.lightAzimuthDeltaDeg;
                out = ApplyAudioModulationToPalette(out, mod);
            }
            return out;
        }

        void Validate() const
        {
            if (width < 1 || height < 1 || width > 7680 || height > 4320 ||
                std::find(MovieFrameRates.begin(), MovieFrameRates.end(), fps) == MovieFrameRates.end() ||
                seconds < 1 || seconds > 3600 || !std::isfinite(start.zoom) || !std::isfinite(endZoom) ||
                start.zoom < FractalEngine::MinZoom || start.zoom > FractalEngine::MaxZoom ||
                endZoom < FractalEngine::MinZoom || endZoom > FractalEngine::MaxZoom || start.maxIterations < 1 ||
                (autoScaleIterations && baseIterations < 1) ||
                !std::isfinite(targetX.ToDouble()) || !std::isfinite(targetY.ToDouble()) ||
                !std::isfinite(start.hpCenterX.ToDouble()) || !std::isfinite(start.hpCenterY.ToDouble()) ||
                !palette.HasValidFrequencyAndPhase() ||
                !std::isfinite(cycleSpeed) || cycleSpeed < MinMovieCycleSpeed || cycleSpeed > MaxMovieCycleSpeed)
                throw std::invalid_argument("Invalid movie resolution, frame rate, duration, or zoom.");
            if (!palette.HasValidLighting())
                throw std::invalid_argument("Invalid 3D directional lighting parameters.");
            if (autoRetarget && (endZoom <= start.zoom || start.juliaSet))
                throw std::invalid_argument("Auto-Pick Target requires zooming in on a fractal's main view.");
            if (!std::isfinite(audioStartOffsetSeconds) || audioStartOffsetSeconds < 0.0)
                throw std::invalid_argument("Audio start offset must be a non-negative finite number of seconds.");
            if (HasAudioTrack() && !audioReactEnabled && !audioMuxEnabled)
                throw std::invalid_argument("Audio soundtrack requires reactivity and/or MP4 audio muxing to be enabled.");
        }

        void ValidateForEncoding() const
        {
            Validate();
            if (width < 2 || height < 2 || (width & 1) != 0 || (height & 1) != 0)
                throw std::invalid_argument("Movie encoding requires even width and height >= 2x2 for 4:2:0 video.");
        }

        FractalConfig CameraAt(double frameIndex) const
        {
            auto camera = start;
            camera.width = width; camera.height = height;
            camera.renderStride = 1;
            camera.edgeRefine = false;
            const double t = ProgressAt(frameIndex);
            const double range = std::log(endZoom) - std::log(start.zoom);
            camera.zoom = ZoomAt(frameIndex);
            if (autoScaleIterations)
            {
                camera.maxIterations = FractalEngine::RecommendMaxIterations(
                    camera.zoom, camera.fractalType, baseIterations);
            }
            if (camera.juliaSet && audioReactEnabled && !m_audioFrames.empty() && audioReactivity.juliaAmount > 1e-4f)
            {
                const auto af = SampleAudioFrameAt(frameIndex);
                camera.juliaX = start.juliaX + BigFloat(af.juliaOffsetX);
                camera.juliaY = start.juliaY + BigFloat(af.juliaOffsetY);
            }
            if (autoRetarget)
            {
                if (m_autoTargets.empty()) throw std::logic_error("Prepare automatic movie targets before rendering.");
                const auto next = std::upper_bound(m_autoTargets.begin(), m_autoTargets.end(), t,
                    [](double at, const AutoTarget& target) { return at < target.progress; });
                const auto state = AdvanceAutoTarget(*std::prev(next), t);
                camera.SetCenter(state.x, state.y);
                return camera;
            }
            if (t == 0) return camera;
            if (t == 1) { camera.SetCenter(targetX, targetY); return camera; }
            // Evaluate each camera from absolute footage time. Use the nearer endpoint as
            // the HP anchor, preserving sub-double displacements even across 300 zoom decades.
            if (std::abs(range) < 1e-8)
                camera.SetCenter(start.hpCenterX + (targetX - start.hpCenterX).Mul(BigFloat(t)),
                    start.hpCenterY + (targetY - start.hpCenterY).Mul(BigFloat(t)));
            else if (range > 0)
            {
                const BigFloat a(std::exp(-range * t) * -std::expm1(-range * (1.0 - t)) / -std::expm1(-range));
                camera.SetCenter(targetX + (start.hpCenterX - targetX).Mul(a), targetY + (start.hpCenterY - targetY).Mul(a));
            }
            else
            {
                const BigFloat b(std::exp(range * (1.0 - t)) * -std::expm1(range * t) / -std::expm1(range));
                camera.SetCenter(start.hpCenterX + (targetX - start.hpCenterX).Mul(b),
                    start.hpCenterY + (targetY - start.hpCenterY).Mul(b));
            }
            return camera;
        }

    private:
        std::vector<AutoTarget> m_autoTargets;
        std::vector<MovieAudioFrame> m_audioFrames;

        AutoTarget AdvanceAutoTarget(const AutoTarget& anchor, double progress) const
        {
            auto state = anchor;
            const double delta = (std::log(endZoom) - std::log(start.zoom)) * (progress - anchor.progress);
            const double q = 3.0 * delta, decay = std::exp(-q);
            const BigFloat dx = anchor.x - anchor.targetX, dy = anchor.y - anchor.targetY;
            const BigFloat travel(delta * decay);
            // Critically damped tracking keeps both position and velocity continuous
            // when a new target replaces the old one. Anchor near the start for tiny
            // steps, and near the target for deep zooms, avoiding double cancellation.
            if (q < .5)
            {
                const BigFloat shift(std::expm1(-q) + q * decay);
                state.x = anchor.x + dx.Mul(shift) + anchor.velocityX.Mul(travel);
                state.y = anchor.y + dy.Mul(shift) + anchor.velocityY.Mul(travel);
            }
            else
            {
                const BigFloat weight((1 + q) * decay);
                state.x = anchor.targetX + dx.Mul(weight) + anchor.velocityX.Mul(travel);
                state.y = anchor.targetY + dy.Mul(weight) + anchor.velocityY.Mul(travel);
            }
            const BigFloat a(1 - q), b(3 * q), d(decay);
            state.velocityX = (anchor.velocityX.Mul(a) - dx.Mul(b)).Mul(d);
            state.velocityY = (anchor.velocityY.Mul(a) - dy.Mul(b)).Mul(d);
            state.progress = progress;
            return state;
        }
    };
}
