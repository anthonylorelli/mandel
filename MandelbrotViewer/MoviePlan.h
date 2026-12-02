#pragma once
#include "MandelbrotEngine.h"
#include "ColorTheme.h"
#include "MovieWriter.h"
#include <array>
#include <atomic>
#include <cmath>
#include <iterator>
#include <stdexcept>

namespace Mandelbrot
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
        MandelbrotConfig start;
        BigFloat targetX, targetY;
        double endZoom{1000.0};
        int width{1920}, height{1080}, fps{30}, seconds{30};
        MovieCodec codec{MovieCodec::H264};
        ColorTheme theme;
        float frequency{1.0f}, phase{}, cycleSpeed{0.0f};
        bool invert{}, motionSmoothing{true};
        bool autoRetarget{};
        bool useGpu{true};
        bool autoScaleIterations{};
        int baseIterations{500};
        uint64_t targetSeed{1};
        uint32_t interior{0xFF000000};
        DirectionalLightingParams lighting{};
        bool histogramEqualize{false};

        static double EndZoomForSpeed(double startZoom, bool zoomIn, double speed, int seconds)
        {
            if (!std::isfinite(startZoom) || startZoom < MandelbrotEngine::MinZoom || startZoom > MandelbrotEngine::MaxZoom ||
                !std::isfinite(speed) || speed < MinMovieZoomSpeed || speed > MaxMovieZoomSpeed || seconds < 1 || seconds > 3600)
                throw std::invalid_argument("Invalid movie duration or zoom speed.");
            const double octaves = (zoomIn ? 1.0 : -1.0) * speed * seconds;
            if (octaves >= std::log2(MandelbrotEngine::MaxZoom / startZoom)) return MandelbrotEngine::MaxZoom;
            if (octaves <= std::log2(MandelbrotEngine::MinZoom / startZoom)) return MandelbrotEngine::MinZoom;
            return std::clamp(startZoom * std::exp2(octaves), MandelbrotEngine::MinZoom, MandelbrotEngine::MaxZoom);
        }

        void SetZoomMotion(bool zoomIn, double speed)
        {
            endZoom = EndZoomForSpeed(start.zoom, zoomIn, speed, seconds);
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

        uint32_t FrameCount() const { return static_cast<uint32_t>(static_cast<uint64_t>(fps) * seconds); }
        double ZoomAt(double frameIndex) const noexcept
        {
            const uint32_t count = FrameCount();
            if (count <= 1) return start.zoom;
            const double t = std::clamp(frameIndex / (count - 1.0), 0.0, 1.0);
            if (t <= 0.0) return start.zoom;
            if (t >= 1.0) return endZoom;
            const double range = std::log(endZoom) - std::log(start.zoom);
            return std::exp(std::log(start.zoom) + range * t);
        }
        float PhaseAt(double frameIndex) const noexcept
        {
            if (cycleSpeed == 0.0f || fps <= 0) return phase;
            const double shifted = static_cast<double>(phase) +
                (frameIndex / static_cast<double>(fps)) * static_cast<double>(cycleSpeed);
            const double wrapped = shifted - std::floor(shifted);
            const float result = static_cast<float>(wrapped);
            return (result >= 1.0f) ? 0.0f : result;
        }
        void Validate() const
        {
            if (width < 1 || height < 1 || width > 7680 || height > 4320 ||
                std::find(MovieFrameRates.begin(), MovieFrameRates.end(), fps) == MovieFrameRates.end() ||
                seconds < 1 || seconds > 3600 || !std::isfinite(start.zoom) || !std::isfinite(endZoom) ||
                start.zoom < MandelbrotEngine::MinZoom || start.zoom > MandelbrotEngine::MaxZoom ||
                endZoom < MandelbrotEngine::MinZoom || endZoom > MandelbrotEngine::MaxZoom || start.maxIterations < 1 ||
                (autoScaleIterations && baseIterations < 1) ||
                !std::isfinite(targetX.ToDouble()) || !std::isfinite(targetY.ToDouble()) ||
                !std::isfinite(start.hpCenterX.ToDouble()) || !std::isfinite(start.hpCenterY.ToDouble()) ||
                !std::isfinite(frequency) || !(frequency > 0.0f) || !std::isfinite(phase) ||
                !std::isfinite(cycleSpeed) || cycleSpeed < MinMovieCycleSpeed || cycleSpeed > MaxMovieCycleSpeed)
                throw std::invalid_argument("Invalid movie resolution, frame rate, duration, or zoom.");
            if (!std::isfinite(lighting.azimuthDeg) || !std::isfinite(lighting.elevationDeg) || !std::isfinite(lighting.strength) ||
                lighting.elevationDeg < DirectionalLightingParams::MinElevationDeg ||
                lighting.elevationDeg > DirectionalLightingParams::MaxElevationDeg ||
                lighting.strength < DirectionalLightingParams::MinStrength ||
                lighting.strength > DirectionalLightingParams::MaxStrength)
                throw std::invalid_argument("Invalid 3D directional lighting parameters.");
            if (autoRetarget && (endZoom <= start.zoom || start.juliaSet))
                throw std::invalid_argument("Auto-Pick Target requires zooming in on a fractal's main view.");
        }

        void ValidateForEncoding() const
        {
            Validate();
            if (width < 2 || height < 2 || (width & 1) != 0 || (height & 1) != 0)
                throw std::invalid_argument("Movie encoding requires even width and height >= 2x2 for 4:2:0 video.");
        }

        MandelbrotConfig CameraAt(double frameIndex) const
        {
            auto camera = start;
            camera.width = width; camera.height = height;
            camera.renderStride = 1;
            camera.edgeRefine = false;
            const uint32_t totalFrames = FrameCount();
            const double t = (totalFrames <= 1) ? 0.0 : std::clamp(frameIndex / (totalFrames - 1.0), 0.0, 1.0);
            const double range = std::log(endZoom) - std::log(start.zoom);
            camera.zoom = ZoomAt(frameIndex);
            if (autoScaleIterations)
            {
                camera.maxIterations = MandelbrotEngine::RecommendMaxIterations(
                    camera.zoom, camera.fractalType, baseIterations);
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
