#pragma once
#include "MandelbrotEngine.h"
#include "ViewportTransform.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace Mandelbrot
{
    struct FrameTransform
    {
        double scale{ 1.0 };
        double x{};
        double y{};
    };

    constexpr double MaxPresentationScale = 1.45;
    constexpr double AnimationGuardBandRatio = 0.10;

    inline MandelbrotConfig AnimationRenderConfig(const MandelbrotConfig& viewport)
    {
        auto frame = viewport;
        // Keep the coarse grid stable throughout motion. Camera speed absorbs rendering
        // pressure instead of changing which fine features are reconstructed each frame.
        frame.renderStride = 2;
        frame.edgeRefine = true;
        if (viewport.width <= 0 || viewport.height <= 0) return frame;
        // Preserve complex-plane pixel spacing while adding a guard band on each edge.
        frame.width += 2 * static_cast<int>(std::ceil(viewport.width * AnimationGuardBandRatio));
        frame.height += 2 * static_cast<int>(std::ceil(viewport.height * AnimationGuardBandRatio));
        frame.zoom *= static_cast<double>(viewport.width) / frame.width;
        const double safeViewZoom = (!std::isfinite(viewport.zoom) || viewport.zoom < 1e-12)
            ? 1e-12
            : std::min(viewport.zoom, MaxZoom);
        frame.demSpanOverride = (viewport.demSpanOverride > 0.0 && std::isfinite(viewport.demSpanOverride))
            ? viewport.demSpanOverride
            : (3.0 / safeViewZoom);
        return frame;
    }

    inline MandelbrotConfig FrameViewport(const MandelbrotConfig& frame, int width, int height)
    {
        auto view = frame;
        view.width = width;
        view.height = height;
        view.demSpanOverride = 0.0;
        if (width > 0 && frame.width > 0)
        {
            view.zoom *= static_cast<double>(frame.width) / width;
        }
        return view;
    }

    // Pixel-boundary coordinates: a sample at index (x,y) is located at (x+0.5,y+0.5).
    inline FrameTransform FrameToViewport(const MandelbrotConfig& frame, const MandelbrotConfig& view)
    {
        if (frame.width <= 0 || frame.height <= 0 || view.width <= 0 || view.height <= 0 ||
            !(frame.zoom > 0.0) || !(view.zoom > 0.0)) return {};
        const auto frameVt = ViewportTransform::FromRenderConfig(frame);
        const auto viewVt = ViewportTransform::FromRenderConfig(view);
        const double pixelsPerUnit = viewVt.PixelsPerUnit();
        const double scale = (viewVt.zoom / frameVt.zoom) * (static_cast<double>(view.width) / frame.width);
        return { scale,
            view.width * 0.5 - frame.width * 0.5 * scale +
                (frame.hpCenterX - view.hpCenterX).ToDouble() * pixelsPerUnit,
            view.height * 0.5 - frame.height * 0.5 * scale +
                (view.hpCenterY - frame.hpCenterY).ToDouble() * pixelsPerUnit };
    }

    inline bool FrameCoversViewport(const MandelbrotConfig& frame, const MandelbrotConfig& view)
    {
        if (frame.fractalType != view.fractalType || frame.juliaSet != view.juliaSet ||
            (frame.juliaSet && (frame.juliaX != view.juliaX || frame.juliaY != view.juliaY)) ||
            frame.width <= 0 || frame.height <= 0 ||
            view.width <= 0 || view.height <= 0 || !(frame.zoom > 0.0) || !(view.zoom > 0.0)) return false;
        const auto t = FrameToViewport(frame, view);
        constexpr double epsilon = 1e-6;
        return std::isfinite(t.scale) && std::isfinite(t.x) && std::isfinite(t.y) &&
            t.scale > 0.0 && t.scale <= MaxPresentationScale + epsilon &&
            t.x <= epsilon && t.y <= epsilon &&
            t.x + t.scale * frame.width >= view.width - epsilon &&
            t.y + t.scale * frame.height >= view.height - epsilon;
    }

    // Interpolate the affine screen transform, keeping complex centers in high precision.
    // Centers must be weighted by zoom to make translation linear along with scale.
    inline MandelbrotConfig InterpolateCamera(const MandelbrotConfig& from, const MandelbrotConfig& to, double progress)
    {
        if (progress <= 0.0 || !(from.zoom > 0.0) || !(to.zoom > 0.0)) return from;
        if (progress >= 1.0) return to;
        auto view = to;
        const double ratio = to.zoom / from.zoom;
        const double scale = 1.0 + progress * (ratio - 1.0);
        view.zoom = std::clamp(from.zoom * scale, MandelbrotEngine::MinZoom, MandelbrotEngine::MaxZoom);
        const BigFloat weight(progress * ratio / scale);
        view.SetCenter(from.hpCenterX + (to.hpCenterX - from.hpCenterX) * weight,
            from.hpCenterY + (to.hpCenterY - from.hpCenterY) * weight);
        return view;
    }

    inline MandelbrotConfig LimitCameraToFrame(
        const MandelbrotConfig& frame, const MandelbrotConfig& from, const MandelbrotConfig& requested)
    {
        if (requested.fractalType != from.fractalType ||
            requested.juliaSet != from.juliaSet ||
            (from.juliaSet && (requested.juliaX != from.juliaX || requested.juliaY != from.juliaY)) ||
            requested.width != from.width || requested.height != from.height)
            return from;
        if (!FrameCoversViewport(frame, from)) return FrameViewport(frame, requested.width, requested.height);
        const auto a = FrameToViewport(frame, from);
        const auto b = FrameToViewport(frame, requested);
        if (!std::isfinite(b.scale) || !std::isfinite(b.x) || !std::isfinite(b.y)) return from;
        double progress = 1.0;
        auto constrain = [&](double start, double end)
        {
            if (end < 0.0 && end < start)
            {
                progress = (start <= 0.0) ? 0.0 : std::min(progress, start / (start - end));
            }
        };
        constrain(MaxPresentationScale - a.scale, MaxPresentationScale - b.scale);
        constrain(-a.x, -b.x);
        constrain(-a.y, -b.y);
        constrain(a.x + a.scale * frame.width - from.width, b.x + b.scale * frame.width - requested.width);
        constrain(a.y + a.scale * frame.height - from.height, b.y + b.scale * frame.height - requested.height);
        return InterpolateCamera(from, requested, std::clamp(progress, 0.0, 1.0));
    }

    inline double PresentationZoomSpeed(double requested, double renderMs)
    {
        if (!(requested > 0.0) || !std::isfinite(requested)) return 0.0;
        const double safeRenderMs = std::isfinite(renderMs) ? std::max(0.0, renderMs) : 0.0;
        // Target ~16% scale change per 1.25 render intervals so steady-state stays sharp
        // while leaving generous headroom inside MaxPresentationScale and the guard band.
        return std::min(requested, std::log2(1.16) / std::max(0.016, safeRenderMs * 0.00125));
    }

    // Softly cushions camera velocity only as motion actively approaches a coverage or
    // stretch boundary of `frame`, avoiding abrupt brick-wall stops during render spikes.
    inline double DirectionalFrameBrake(
        const MandelbrotConfig& frame, const MandelbrotConfig& from, const MandelbrotConfig& requested)
    {
        if (requested.fractalType != from.fractalType ||
            requested.juliaSet != from.juliaSet ||
            (from.juliaSet && (requested.juliaX != from.juliaX || requested.juliaY != from.juliaY)) ||
            requested.width != from.width || requested.height != from.height)
            return 0.0;
        if (!FrameCoversViewport(frame, from)) return 0.0;
        const auto a = FrameToViewport(frame, from);
        const auto b = FrameToViewport(frame, requested);
        if (!std::isfinite(b.scale) || !std::isfinite(b.x) || !std::isfinite(b.y)) return 0.0;

        constexpr double kCushionFraction = 0.35;
        constexpr double kMinBrakeFloor = 0.06;
        const double scaleSpan = std::max(0.05, MaxPresentationScale - 1.0);
        const double edgeSpanX = std::max(1.0, from.width * AnimationGuardBandRatio);
        const double edgeSpanY = std::max(1.0, from.height * AnimationGuardBandRatio);

        double minMargin = 1.0;
        auto observe = [&](double start, double end, double span)
        {
            if (end < start)
            {
                minMargin = std::min(minMargin, std::clamp(start / span, 0.0, 1.0));
            }
        };
        observe(MaxPresentationScale - a.scale, MaxPresentationScale - b.scale, scaleSpan);
        observe(-a.x, -b.x, edgeSpanX);
        observe(-a.y, -b.y, edgeSpanY);
        observe(a.x + a.scale * frame.width - from.width, b.x + b.scale * frame.width - requested.width, edgeSpanX);
        observe(a.y + a.scale * frame.height - from.height, b.y + b.scale * frame.height - requested.height, edgeSpanY);

        if (minMargin >= kCushionFraction) return 1.0;
        const double u = std::clamp(minMargin / kCushionFraction, 0.0, 1.0);
        const double smooth = u * u * (3.0 - 2.0 * u);
        return kMinBrakeFloor + (1.0 - kMinBrakeFloor) * smooth;
    }

    // Predicts a guard-band render frame slightly ahead along the active zoom trajectory
    // so completed frames arrive centered near scale 1.0 with full headroom, while
    // guaranteeing coverage of the current camera even if rendering finishes immediately.
    inline MandelbrotConfig PredictAnimationRenderConfig(
        const MandelbrotConfig& camera,
        const BigFloat& targetX,
        const BigFloat& targetY,
        bool zoomIn,
        double speed,
        double panBlend,
        double leadSeconds)
    {
        if (camera.width <= 0 || camera.height <= 0 || !(camera.zoom > 0.0) ||
            !(speed > 0.0) || !std::isfinite(speed) ||
            !(leadSeconds > 0.0) || !std::isfinite(leadSeconds))
        {
            return AnimationRenderConfig(camera);
        }

        const double clampedLead = std::clamp(leadSeconds, 0.0, 0.25);
        const double rawExponent = (zoomIn ? 1.0 : -1.0) * speed * clampedLead;
        // Keep predicted zoom comfortably inside guard-band and presentation-scale margins.
        constexpr double kMaxInLeadFactor = 1.09;
        constexpr double kMinOutLeadFactor = 1.0 / 1.15;
        const double clampedFactor = std::clamp(std::exp2(rawExponent), kMinOutLeadFactor, kMaxInLeadFactor);
        const double clampedLogFactor = std::log2(clampedFactor);

        const double marginX = camera.width * 0.02;
        const double marginY = camera.height * 0.02;
        constexpr double kMaxImmediateScale = 1.25;

        for (double scale = 1.0; scale >= 0.25; scale *= 0.5)
        {
            const double factor = std::exp2(clampedLogFactor * scale);
            if (std::abs(factor - 1.0) < 1e-6) break;

            auto predicted = camera;
            MandelbrotEngine::StepZoomAnimation(predicted, targetX, targetY, factor, panBlend);
            const auto candidate = AnimationRenderConfig(predicted);
            const auto t = FrameToViewport(candidate, camera);
            if (std::isfinite(t.scale) && std::isfinite(t.x) && std::isfinite(t.y) &&
                t.scale > 0.0 && t.scale <= kMaxImmediateScale &&
                t.x <= -marginX && t.y <= -marginY &&
                t.x + t.scale * candidate.width >= camera.width + marginX &&
                t.y + t.scale * candidate.height >= camera.height + marginY)
            {
                return candidate;
            }
        }
        return AnimationRenderConfig(camera);
    }

    // Smoothly paces live zoom velocity from end-to-end frame turnaround times and any
    // currently in-flight render duration so motion glides through render-time variations.
    struct ZoomMotionPacer
    {
        double smoothedRenderMs{ 16.0 };
        double currentSpeed{ 0.0 };
        bool hasRenderEstimate{ false };
        bool hasSpeed{ false };

        void Reset(double initialRenderMs = 16.0, double initialSpeed = 0.0) noexcept
        {
            const bool validRender = std::isfinite(initialRenderMs) && initialRenderMs > 0.0;
            smoothedRenderMs = validRender ? std::clamp(initialRenderMs, 4.0, 5000.0) : 16.0;
            hasRenderEstimate = validRender;
            const bool validSpeed = std::isfinite(initialSpeed) && initialSpeed > 0.0;
            currentSpeed = validSpeed ? initialSpeed : 0.0;
            hasSpeed = validSpeed;
        }

        void RecordFrameTurnaround(double turnaroundMs) noexcept
        {
            if (!std::isfinite(turnaroundMs) || turnaroundMs <= 0.0) return;
            const double clamped = std::clamp(turnaroundMs, 2.0, 5000.0);
            if (!hasRenderEstimate)
            {
                smoothedRenderMs = clamped;
                hasRenderEstimate = true;
                return;
            }
            const double alpha = (clamped > smoothedRenderMs) ? 0.35 : 0.12;
            smoothedRenderMs += alpha * (clamped - smoothedRenderMs);
        }

        double AdvanceSpeed(double requestedSpeed, double dtSeconds, double inFlightMs, double boundaryBrake = 1.0) noexcept
        {
            const double req = (std::isfinite(requestedSpeed) && requestedSpeed > 0.0) ? requestedSpeed : 0.0;
            const double dt = (std::isfinite(dtSeconds) && dtSeconds > 0.0) ? std::clamp(dtSeconds, 0.0005, 0.1) : 0.016;
            const double inFlight = (std::isfinite(inFlightMs) && inFlightMs > 0.0) ? inFlightMs : 0.0;
            const double brake = std::clamp(std::isfinite(boundaryBrake) ? boundaryBrake : 1.0, 0.0, 1.0);
            const double effectiveRenderMs = std::max(smoothedRenderMs, inFlight);
            const double rawTargetSpeed = PresentationZoomSpeed(req, effectiveRenderMs);
            const double brakedTarget = rawTargetSpeed * brake;

            if (!hasSpeed)
            {
                currentSpeed = brakedTarget;
                hasSpeed = true;
            }
            else if (brakedTarget < currentSpeed)
            {
                // Slew render-time and slider decelerations smoothly over tauDown, while still
                // following the smooth C1 boundary brake curve downward promptly so inertia
                // cannot overshoot into the hard coverage clamp.
                const double tauDown = 0.08;
                const double slewedBase = (rawTargetSpeed < currentSpeed)
                    ? (currentSpeed + (rawTargetSpeed - currentSpeed) * (1.0 - std::exp(-dt / tauDown)))
                    : rawTargetSpeed;
                currentSpeed = std::min(currentSpeed, slewedBase * brake);
            }
            else
            {
                // Ramp smoothly back up when a new frame restores headroom or renders speed up
                // so frame swaps never cause an abrupt velocity lunge.
                const double tauUp = 0.25;
                const double blend = 1.0 - std::exp(-dt / tauUp);
                currentSpeed += (brakedTarget - currentSpeed) * blend;
            }

            return std::max(0.0, currentSpeed);
        }

        double PredictiveLeadSeconds() const noexcept
        {
            return std::clamp(smoothedRenderMs * 0.00075, 0.0, 0.20);
        }
    };

    // Export the viewport, rather than the larger guard-band bitmap, using the same affine
    // mapping as presentation. Bilinear sampling matches the temporarily transformed image.
    inline std::vector<uint8_t> SnapshotViewport(
        const uint8_t* source, const MandelbrotConfig& frame, const MandelbrotConfig& view)
    {
        if (view.width <= 0 || view.height <= 0) return {};
        const size_t byteCount = static_cast<size_t>(view.width) * view.height * 4;
        std::vector<uint8_t> pixels(byteCount, 0);
        if (!source || frame.width <= 0 || frame.height <= 0 || !(frame.zoom > 0.0) || !(view.zoom > 0.0))
        {
            return pixels;
        }
        const auto t = FrameToViewport(frame, view);
        if (!std::isfinite(t.scale) || !(t.scale > 0.0) || !std::isfinite(t.x) || !std::isfinite(t.y))
        {
            return pixels;
        }
        if (frame.width == view.width && frame.height == view.height &&
            std::abs(t.scale - 1.0) < 1e-9 && std::abs(t.x) < 1e-9 && std::abs(t.y) < 1e-9)
        {
            std::memcpy(pixels.data(), source, byteCount);
            return pixels;
        }
        for (int y = 0; y < view.height; ++y)
        {
            const double sy = std::clamp(((y + 0.5) - t.y) / t.scale - 0.5, 0.0, frame.height - 1.0);
            const int y0 = static_cast<int>(sy), y1 = std::min(y0 + 1, frame.height - 1);
            const double fy = sy - y0;
            for (int x = 0; x < view.width; ++x)
            {
                const double sx = std::clamp(((x + 0.5) - t.x) / t.scale - 0.5, 0.0, frame.width - 1.0);
                const int x0 = static_cast<int>(sx), x1 = std::min(x0 + 1, frame.width - 1);
                const double fx = sx - x0;
                for (int c = 0; c < 4; ++c)
                {
                    auto sample = [&](int px, int py) { return source[(static_cast<size_t>(py) * frame.width + px) * 4 + c]; };
                    const double top = sample(x0, y0) * (1.0 - fx) + sample(x1, y0) * fx;
                    const double bottom = sample(x0, y1) * (1.0 - fx) + sample(x1, y1) * fx;
                    pixels[(static_cast<size_t>(y) * view.width + x) * 4 + c] =
                        static_cast<uint8_t>(std::clamp(std::round(top * (1.0 - fy) + bottom * fy), 0.0, 255.0));
                }
            }
        }
        return pixels;
    }

    // HiDPI coordinate and presentation helpers converting between WinUI DIPs and physical bitmap pixels.
    inline double SanitizeRasterizationScale(double rawScale) noexcept
    {
        return (std::isfinite(rawScale) && rawScale >= 0.25 && rawScale <= 16.0) ? rawScale : 1.0;
    }

    inline int DipToPhysicalPixels(double dipSize, double rasterScale, int minPixels = 64) noexcept
    {
        const int floorPixels = std::max(1, minPixels);
        if (!std::isfinite(dipSize) || dipSize <= 0.0) return floorPixels;
        const double scale = SanitizeRasterizationScale(rasterScale);
        const double scaled = dipSize * scale;
        if (!std::isfinite(scaled) || scaled >= 65536.0) return std::max(floorPixels, 65536);
        const int rounded = static_cast<int>(std::lround(std::max(1.0, scaled)));
        return std::max(floorPixels, rounded);
    }

    inline double DipDeltaToPhysical(double dipDelta, double rasterScale) noexcept
    {
        return std::isfinite(dipDelta) ? (dipDelta * SanitizeRasterizationScale(rasterScale)) : 0.0;
    }

    inline double DipCanvasToPhysicalCanvas(double dipCoord, double rasterScale) noexcept
    {
        return std::isfinite(dipCoord) ? (dipCoord * SanitizeRasterizationScale(rasterScale)) : 0.0;
    }

    inline double DipCanvasToPhysicalPixelCenter(double dipCoord, double rasterScale) noexcept
    {
        return DipCanvasToPhysicalCanvas(dipCoord, rasterScale) - 0.5;
    }

    inline double PhysicalToDip(double physicalCoord, double rasterScale) noexcept
    {
        return std::isfinite(physicalCoord) ? (physicalCoord / SanitizeRasterizationScale(rasterScale)) : 0.0;
    }

    // Converts a physical-pixel FrameTransform into DIP translation offsets for an Image element
    // sized to (frame.width / rasterScale) x (frame.height / rasterScale) DIPs.
    inline FrameTransform FrameToDipViewport(
        const MandelbrotConfig& frame,
        const MandelbrotConfig& view,
        double rasterScale)
    {
        const double scale = SanitizeRasterizationScale(rasterScale);
        auto t = FrameToViewport(frame, view);
        t.x /= scale;
        t.y /= scale;
        return t;
    }
}
