#pragma once
#include "FractalConfig.h"
#include <algorithm>
#include <cmath>

namespace Mandelbrot
{
    // Internal rendering zoom floor — distinct from user-facing MinZoom (0.15) so
    // guard-band animation frames and oversampled keyframes whose effective zoom dips
    // below MinZoom render with exact, unclipped pixel spacing.
    inline constexpr double kMinRenderZoom = 1e-12;

    inline double ClampRenderZoom(double zoom) noexcept
    {
        if (!std::isfinite(zoom) || zoom < kMinRenderZoom) return kMinRenderZoom;
        if (zoom > MaxZoom) return MaxZoom;
        return zoom;
    }

    // Unified complex-plane viewport transform separating pixel-center indices (px, py)
    // from continuous canvas/boundary coordinates (x, y).
    // Pixel (px, py) covers [px, px + 1] x [py, py + 1] in canvas space and is sampled at (px + 0.5, py + 0.5).
    struct ViewportTransform
    {
        int width{ 0 };
        int height{ 0 };
        double zoom{ 1.0 };     // clamped to [kMinRenderZoom, MaxZoom]
        double spanX{ 3.0 };
        double spanY{ 3.0 };
        double step{ 1.0 };     // complex-plane delta per pixel (spanX / width == spanY / height)
        BigFloat centerX{};
        BigFloat centerY{};

        static ViewportTransform FromRenderConfig(const FractalConfig& cfg) noexcept
        {
            ViewportTransform vt{};
            vt.width = cfg.width;
            vt.height = cfg.height;
            vt.zoom = ClampRenderZoom(cfg.zoom);
            vt.centerX = cfg.hpCenterX;
            vt.centerY = cfg.hpCenterY;
            if (cfg.width > 0 && cfg.height > 0)
            {
                vt.spanX = 3.0 / vt.zoom;
                vt.step = vt.spanX / static_cast<double>(cfg.width);
                vt.spanY = vt.step * static_cast<double>(cfg.height);
            }
            return vt;
        }

        static ViewportTransform FromDimensions(
            int w,
            int h,
            double cx,
            double cy,
            double z) noexcept
        {
            ViewportTransform vt{};
            vt.width = w;
            vt.height = h;
            vt.zoom = ClampRenderZoom(z);
            vt.centerX = BigFloat(cx);
            vt.centerY = BigFloat(cy);
            if (w > 0 && h > 0)
            {
                vt.spanX = 3.0 / vt.zoom;
                vt.step = vt.spanX / static_cast<double>(w);
                vt.spanY = vt.step * static_cast<double>(h);
            }
            return vt;
        }

        bool IsValid() const noexcept
        {
            return width > 0 && height > 0 && std::isfinite(step) && step > 0.0;
        }

        double PixelsPerUnit() const noexcept
        {
            return (width > 0 && height > 0) ? ((zoom / 3.0) * static_cast<double>(width)) : 0.0;
        }

        // Pixel-center convention: sample index (px, py) lies at canvas position (px + 0.5, py + 0.5).
        void PixelCenterToOffset(double px, double py, double& outDx, double& outDy) const noexcept
        {
            outDx = ((px + 0.5) - static_cast<double>(width) * 0.5) * step;
            outDy = (static_cast<double>(height) * 0.5 - (py + 0.5)) * step;
        }

        // Canvas/boundary convention: continuous coordinate in [0, width] x [0, height].
        void CanvasPointToOffset(double x, double y, double& outDx, double& outDy) const noexcept
        {
            outDx = (x - static_cast<double>(width) * 0.5) * step;
            outDy = (static_cast<double>(height) * 0.5 - y) * step;
        }

        void OffsetToPixelCenter(double dx, double dy, double& outPx, double& outPy) const noexcept
        {
            const double ppu = PixelsPerUnit();
            outPx = dx * ppu + static_cast<double>(width) * 0.5 - 0.5;
            outPy = static_cast<double>(height) * 0.5 - dy * ppu - 0.5;
        }

        void OffsetToCanvasPoint(double dx, double dy, double& outX, double& outY) const noexcept
        {
            const double ppu = PixelsPerUnit();
            outX = static_cast<double>(width) * 0.5 + dx * ppu;
            outY = static_cast<double>(height) * 0.5 - dy * ppu;
        }
    };
}
