#pragma once
#include "MandelbrotEngine.h"
#include "ViewportTransform.h"
#include <algorithm>
#include <cmath>
#include <utility>

namespace Mandelbrot
{
    // Canvas coordinates refer to pixel boundaries, keeping the selected point under the cursor.
    inline std::pair<BigFloat, BigFloat> ViewportPoint(const MandelbrotConfig& view, double x, double y)
    {
        auto safeView = view;
        if (safeView.width <= 0) safeView.width = 1;
        if (safeView.height <= 0) safeView.height = 1;
        const auto vt = ViewportTransform::FromRenderConfig(safeView);
        double dx = 0.0;
        double dy = 0.0;
        vt.CanvasPointToOffset(x, y, dx, dy);
        return { view.hpCenterX + BigFloat(dx), view.hpCenterY + BigFloat(dy) };
    }

    inline std::pair<double, double> ProjectPoint(const MandelbrotConfig& view, const BigFloat& x, const BigFloat& y)
    {
        const auto vt = ViewportTransform::FromRenderConfig(view);
        double outX = 0.0;
        double outY = 0.0;
        vt.OffsetToCanvasPoint((x - view.hpCenterX).ToDouble(), (y - view.hpCenterY).ToDouble(), outX, outY);
        return { outX, outY };
    }

    inline bool SupportsJuliaCompanion(FractalType type) noexcept
    {
        return GetFractalDescriptor(type).supportsJulia;
    }

    inline void ResetJuliaView(MandelbrotConfig& view)
    {
        if (!SupportsJuliaCompanion(view.fractalType))
            view.fractalType = FractalType::Mandelbrot;
        view.juliaSet = true;
        view.SetCenter(0.0, 0.0);
        // |z| > sqrt(|c|)+1 is an escape radius. Fit its disk in either viewport aspect.
        const double radius = std::max(2.0, std::sqrt(std::hypot(view.juliaX.ToDouble(), view.juliaY.ToDouble())) + 1.0);
        const double aspect = std::min(1.0, static_cast<double>(std::max(1, view.height)) / std::max(1, view.width));
        view.zoom = std::clamp(3.0 * aspect / (2.2 * radius), MandelbrotEngine::MinZoom, MandelbrotEngine::MaxZoom);
        view.renderStride = 1;
        view.edgeRefine = true;
    }
}
