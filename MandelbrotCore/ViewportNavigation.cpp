#include "ViewportNavigation.h"
#include "ViewportTransform.h"
#include <algorithm>
#include <cmath>

namespace Mandelbrot
{
    void ScreenToComplex(
        double px, double py,
        int width, int height,
        double centerX, double centerY, double zoom,
        double& outCx, double& outCy)
    {
        if (width <= 0 || height <= 0)
        {
            outCx = centerX;
            outCy = centerY;
            return;
        }
        const auto vt = ViewportTransform::FromDimensions(width, height, centerX, centerY, zoom);
        double dx = 0.0;
        double dy = 0.0;
        vt.PixelCenterToOffset(px, py, dx, dy);
        outCx = centerX + dx;
        outCy = centerY + dy;
    }

    void ComplexToScreen(
        double cx, double cy,
        int width, int height,
        double centerX, double centerY, double zoom,
        double& outPx, double& outPy)
    {
        if (width <= 0 || height <= 0)
        {
            outPx = 0.0;
            outPy = 0.0;
            return;
        }
        const auto vt = ViewportTransform::FromDimensions(width, height, centerX, centerY, zoom);
        vt.OffsetToPixelCenter(cx - centerX, cy - centerY, outPx, outPy);
    }

    void ZoomViewport(
        FractalConfig& config,
        double factor,
        double pivotPx,
        double pivotPy)
    {
        if (config.width <= 0 || config.height <= 0 || factor <= 0.0) return;

        const double oldZoom = std::clamp(config.zoom, MinZoom, MaxZoom);
        const double newZoom = std::clamp(oldZoom * factor, MinZoom, MaxZoom);
        const double effectiveFactor = newZoom / oldZoom;

        auto oldCfg = config;
        oldCfg.zoom = oldZoom;
        const auto vt = ViewportTransform::FromRenderConfig(oldCfg);

        // Offset of pivot relative to current center in complex plane (represented in double without adding centerX!)
        double relX = 0.0;
        double relY = 0.0;
        vt.PixelCenterToOffset(pivotPx, pivotPy, relX, relY);

        // To keep the pivot fixed on screen: newCenter = oldCenter + rel * (1 - 1 / effectiveFactor)
        const double scaleDiff = 1.0 - (1.0 / effectiveFactor);
        const double shiftX = relX * scaleDiff;
        const double shiftY = relY * scaleDiff;

        config.SetCenter(config.hpCenterX + BigFloat(shiftX), config.hpCenterY + BigFloat(shiftY));
        config.zoom = newZoom;
    }

    void PanViewport(
        FractalConfig& config,
        const BigFloat& startX,
        const BigFloat& startY,
        double deltaPx,
        double deltaPy)
    {
        if (config.width <= 0 || config.height <= 0) return;

        auto clampedCfg = config;
        clampedCfg.zoom = std::clamp(config.zoom, MinZoom, MaxZoom);
        const auto vt = ViewportTransform::FromRenderConfig(clampedCfg);

        const double shiftX = -deltaPx * vt.step;
        const double shiftY = deltaPy * vt.step;

        config.SetCenter(startX + BigFloat(shiftX), startY + BigFloat(shiftY));
    }

    bool StepZoomAnimation(
        FractalConfig& config,
        const BigFloat& targetX,
        const BigFloat& targetY,
        double zoomFactor,
        double panBlend)
    {
        if (zoomFactor <= 0.0 || std::isnan(zoomFactor) || std::isinf(zoomFactor) || zoomFactor == 1.0)
        {
            return false;
        }

        const double oldZoom = std::clamp(config.zoom, MinZoom, MaxZoom);
        if ((zoomFactor > 1.0 && oldZoom >= MaxZoom) || (zoomFactor < 1.0 && oldZoom <= MinZoom))
        {
            config.SetCenter(targetX, targetY);
            return false;
        }

        const double newZoom = std::clamp(oldZoom * zoomFactor, MinZoom, MaxZoom);
        const BigFloat dx = config.hpCenterX - targetX;
        const BigFloat dy = config.hpCenterY - targetY;

        if (dx.IsZero() && dy.IsZero())
        {
            config.SetCenter(targetX, targetY);
        }
        else
        {
            auto clampedCfg = config;
            clampedCfg.width = std::max(1, config.width);
            clampedCfg.height = std::max(1, config.height);
            clampedCfg.zoom = oldZoom;
            const auto vt = ViewportTransform::FromRenderConfig(clampedCfg);

            const double absDx = std::abs(dx.ToDouble());
            const double absDy = std::abs(dy.ToDouble());
            const double ppu = vt.PixelsPerUnit();
            const double pxDistX = absDx * ppu;
            const double pxDistY = absDy * ppu;

            // If target is far outside the surrounding viewport or already within 0.25 pixels of center, lock directly
            if (absDx > vt.spanX * 2.0 || absDy > vt.spanY * 2.0 || (pxDistX < 0.25 && pxDistY < 0.25))
            {
                config.SetCenter(targetX, targetY);
            }
            else
            {
                const double stepRatio = (zoomFactor >= 1.0) ? (oldZoom / newZoom) : (newZoom / oldZoom);
                const double clampedBlend = std::clamp(panBlend, 0.05, 1.0);
                const double decay = std::pow(stepRatio, 3.0 * clampedBlend);
                const BigFloat bfDecay(decay);
                config.SetCenter(targetX + dx * bfDecay, targetY + dy * bfDecay);
            }
        }

        config.zoom = newZoom;
        return (newZoom > MinZoom && newZoom < MaxZoom);
    }

    int RecommendMaxIterations(
        double zoom,
        FractalType type,
        int baseIterations)
    {
        const double clampedZoom = std::max(1.0, zoom);
        const double log10Zoom = std::log10(clampedZoom);

        if (GetFractalDescriptor(type).isNewtonBasin)
        {
            // Newton's method converges quadratically once separated, needing a gentler iteration growth
            const int scaled = static_cast<int>(std::round(100.0 + 45.0 * log10Zoom + 2.5 * log10Zoom * log10Zoom));
            return std::clamp(std::max(baseIterations, scaled), 50, 50000);
        }

        // Escape-time fractals require progressively higher iteration budgets as filaments thin out at depth
        const int scaled = static_cast<int>(std::round(300.0 + 100.0 * log10Zoom + 8.0 * log10Zoom * log10Zoom));
        return std::clamp(std::max(baseIterations, scaled), 50, 50000);
    }
}
