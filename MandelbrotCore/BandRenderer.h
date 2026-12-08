#pragma once
#include "ColorTheme.h"
#include "FractalConfig.h"
#include "GpuFractalSolver.h"
#include "MandelbrotEngine.h"
#include "PaletteSettings.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <vector>

namespace Mandelbrot::detail
{
    struct ScopedExecutionMode
    {
        MandelbrotEngine& engine;
        ExecutionMode previous;

        ~ScopedExecutionMode() { engine.SetExecutionMode(previous); }
    };

    inline int ComputeGpuBandRows(
        const FractalConfig& cam,
        int bandWidth,
        int bandHeight,
        int maxBandRows,
        uint64_t memBudgetPixels = 4ULL * 1024 * 1024) noexcept
    {
        const int safeW = std::max(1, bandWidth);
        const int safeH = std::max(1, bandHeight);
        const int maxStripByMem = std::max(
            1,
            static_cast<int>(memBudgetPixels / static_cast<size_t>(safeW)) - 2);
        const bool gpuMultiPassEligible =
            (cam.fractalType == FractalType::Mandelbrot &&
             !cam.juliaSet &&
             cam.coloringMode == ColoringMode::EscapeTime &&
             cam.interiorColoringMode == InteriorColoringMode::Solid &&
             cam.zoom >= GpuPerturbationThreshold);
        const uint64_t effectiveDispatchIters = static_cast<uint64_t>(
            gpuMultiPassEligible
                ? std::min(std::max(1, cam.maxIterations), 12288)
                : std::max(1, cam.maxIterations));
        const uint64_t maxStripByTdr64 = 12'000'000'000ULL /
            (static_cast<uint64_t>(safeW) * effectiveDispatchIters);
        const int maxStripByTdr = static_cast<int>(
            std::clamp<uint64_t>(maxStripByTdr64, 16ULL, static_cast<uint64_t>(safeH)));
        const int safeMaxRows = std::max(1, maxBandRows);
        return std::min({ safeMaxRows, maxStripByMem, maxStripByTdr });
    }

    // Geometry of a single horizontal rendering band inside a target sub-rectangle [rectY0, rectY0 + rectHeight),
    // including 1-row top/bottom halos clamped to [0, fullHeight) so 3x3 neighborhoods stay exact across bands.
    struct HorizontalBandSlice
    {
        int localRow{};
        int globalRow{};
        int visibleRows{};
        int topHalo{};
        int bottomHalo{};
        int firstGlobalY{};
        int bandHeight{};
    };

    inline HorizontalBandSlice MakeHorizontalBandSlice(
        int fullHeight,
        int rectY0,
        int rectHeight,
        int localRow,
        int maxBandRows) noexcept
    {
        HorizontalBandSlice slice{};
        slice.localRow = localRow;
        slice.globalRow = rectY0 + localRow;
        slice.visibleRows = std::min(maxBandRows, rectHeight - localRow);
        slice.topHalo = (slice.globalRow > 0) ? 1 : 0;
        slice.bottomHalo = (slice.globalRow + slice.visibleRows < fullHeight) ? 1 : 0;
        slice.firstGlobalY = slice.globalRow - slice.topHalo;
        slice.bandHeight = slice.visibleRows + slice.topHalo + slice.bottomHalo;
        return slice;
    }

    inline BigFloat ComputeHorizontalBandStep(const FractalConfig& fullCam) noexcept
    {
        return BigFloat(3.0 / fullCam.zoom).Mul(BigFloat(1.0 / static_cast<double>(fullCam.width)));
    }

    // Builds the exact sub-camera for a horizontal band whose visible rows begin at `globalY`
    // in a full frame of height `fullH`. Works for both full-width frames and horizontal sub-rects
    // whose base camera already carries the sub-rect width, zoom, and hpCenterX with hpCenterY == fullCam.hpCenterY.
    inline FractalConfig MakeBandCamera(
        const FractalConfig& baseCam,
        const BigFloat& step,
        int fullH,
        int globalY,
        int visibleRows,
        int topHalo,
        int bottomHalo) noexcept
    {
        const int firstGlobalY = globalY - topHalo;
        const int bandHeight = visibleRows + topHalo + bottomHalo;
        const BigFloat rowOffset(static_cast<double>(fullH - bandHeight) * 0.5 - static_cast<double>(firstGlobalY));

        FractalConfig band = baseCam;
        band.height = bandHeight;
        band.renderStride = 1;
        band.edgeRefine = false;
        band.SetCenter(baseCam.hpCenterX, baseCam.hpCenterY + step.Mul(rowOffset));
        return band;
    }

    inline FractalConfig MakeBandCamera(
        const FractalConfig& baseCam,
        const BigFloat& step,
        int fullH,
        const HorizontalBandSlice& slice) noexcept
    {
        return MakeBandCamera(
            baseCam, step, fullH,
            slice.globalRow, slice.visibleRows, slice.topHalo, slice.bottomHalo);
    }

    // Horizontal sub-rectangle camera with 1-px left/right halos clamped to [0, fullCamera.width).
    struct SubRectCameraSpec
    {
        int leftHalo{};
        int rightHalo{};
        int subFirstX{};
        int subWidth{};
        bool fullWidthDirect{};
        BigFloat step{};
        FractalConfig subCamera{};
    };

    inline SubRectCameraSpec MakeSubRectCamera(
        const FractalConfig& fullCamera,
        int rx0,
        int rw,
        int rh) noexcept
    {
        SubRectCameraSpec spec{};
        spec.leftHalo = (rx0 > 0) ? 1 : 0;
        spec.rightHalo = (rx0 + rw < fullCamera.width) ? 1 : 0;
        spec.subFirstX = rx0 - spec.leftHalo;
        spec.subWidth = rw + spec.leftHalo + spec.rightHalo;
        spec.fullWidthDirect = (spec.leftHalo == 0 && spec.rightHalo == 0 && rw == fullCamera.width);
        spec.step = ComputeHorizontalBandStep(fullCamera);

        spec.subCamera = fullCamera;
        spec.subCamera.width = spec.subWidth;
        spec.subCamera.height = rh;
        spec.subCamera.renderStride = 1;
        spec.subCamera.edgeRefine = false;
        spec.subCamera.zoom = spec.fullWidthDirect
            ? fullCamera.zoom
            : (fullCamera.zoom * (static_cast<double>(fullCamera.width) / static_cast<double>(spec.subWidth)));
        if (!spec.fullWidthDirect)
        {
            const double safeFullZoom = (!std::isfinite(fullCamera.zoom) || fullCamera.zoom < 1e-12)
                ? 1e-12
                : std::min(fullCamera.zoom, MaxZoom);
            spec.subCamera.demSpanOverride = (fullCamera.demSpanOverride > 0.0 && std::isfinite(fullCamera.demSpanOverride))
                ? fullCamera.demSpanOverride
                : (3.0 / safeFullZoom);
        }
        const BigFloat subCenterX = spec.fullWidthDirect
            ? fullCamera.hpCenterX
            : (fullCamera.hpCenterX + spec.step.Mul(BigFloat(
                static_cast<double>(spec.subFirstX) +
                static_cast<double>(spec.subWidth) * 0.5 -
                static_cast<double>(fullCamera.width) * 0.5)));
        spec.subCamera.SetCenter(subCenterX, fullCamera.hpCenterY);
        return spec;
    }

    // Drives horizontal band iteration over [startLocalRow, rectHeight) inside a full frame of height `fullHeight`.
    // Returns false if canceled or aborted by `onBand(slice, bandCamera)`.
    template <typename BandCallback>
    bool ForEachHorizontalBand(
        const FractalConfig& baseCamera,
        const BigFloat& step,
        int fullHeight,
        int rectY0,
        int rectHeight,
        int startLocalRow,
        int maxBandRows,
        const std::atomic<bool>& cancel,
        BandCallback&& onBand)
    {
        if (rectHeight <= 0 || startLocalRow >= rectHeight) return true;
        if (maxBandRows < 1) return false;
        for (int localRow = startLocalRow; localRow < rectHeight; localRow += maxBandRows)
        {
            if (cancel.load(std::memory_order_relaxed)) return false;
            const HorizontalBandSlice slice = MakeHorizontalBandSlice(
                fullHeight, rectY0, rectHeight, localRow, maxBandRows);
            const FractalConfig bandCam = MakeBandCamera(baseCamera, step, fullHeight, slice);
            if (!onBand(slice, bandCam)) return false;
        }
        return !cancel.load(std::memory_order_relaxed);
    }

    // Renders a rectangular region [rx0, rx0 + rw) x [ry0 + startLocalRow, ry0 + rh) band-by-band on the CPU,
    // maintaining 1-pixel halos on all interior edges so adaptive 4x subpixel AA and 3D lighting match a
    // full-frame render bit-for-bit. Calls `onVisibleBand(slice, visiblePixels, subWidth, leftHalo)` per band.
    template <typename VisibleBandCallback>
    bool RenderBandedRect(
        const FractalConfig& fullCamera,
        int rx0,
        int ry0,
        int rw,
        int rh,
        int startLocalRow,
        int bandRows,
        const ColorTheme& theme,
        const RecolorStyle& style,
        const HistogramCdf* histPtr,
        MandelbrotEngine& engine,
        const std::atomic<bool>& cancel,
        VisibleBandCallback&& onVisibleBand)
    {
        if (rw <= 0 || rh <= 0 || startLocalRow >= rh) return true;
        const SubRectCameraSpec spec = MakeSubRectCamera(fullCamera, rx0, rw, rh);

        std::vector<float> iterations;
        std::vector<SubpixelSamples> subpixels;
        std::vector<uint32_t> painted;

        return ForEachHorizontalBand(
            spec.subCamera,
            spec.step,
            fullCamera.height,
            ry0,
            rh,
            startLocalRow,
            bandRows,
            cancel,
            [&](const HorizontalBandSlice& slice, const FractalConfig& bandCam) -> bool
            {
                const size_t bandCount = static_cast<size_t>(spec.subWidth) * static_cast<size_t>(slice.bandHeight);
                painted.resize(bandCount);
                engine.Compute(bandCam, iterations, &cancel, &subpixels);
                if (cancel.load(std::memory_order_relaxed)) return false;

                theme.Recolor(
                    iterations,
                    painted.data(),
                    bandCount,
                    style,
                    RecolorContext{ bandCam.fractalType, bandCam.width, &subpixels, false, histPtr });

                const uint32_t* visibleBase =
                    painted.data() + static_cast<size_t>(slice.topHalo) * static_cast<size_t>(spec.subWidth);
                return onVisibleBand(slice, visibleBase, spec.subWidth, spec.leftHalo);
            });
    }

    // Convenience wrapper copying visible pixels from each band into a destination BGRA buffer of stride `dstStride`.
    inline void CopyVisibleBandToRect(
        uint32_t* dstPixels,
        int dstStride,
        int rx0,
        int globalRow,
        int rw,
        int visibleRows,
        const uint32_t* visibleSubPixels,
        int subWidth,
        int leftHalo) noexcept
    {
        if (leftHalo == 0 && subWidth == rw && rx0 == 0 && dstStride == rw)
        {
            uint32_t* dstRow = dstPixels + static_cast<size_t>(globalRow) * static_cast<size_t>(dstStride);
            std::memcpy(dstRow, visibleSubPixels, static_cast<size_t>(rw) * static_cast<size_t>(visibleRows) * sizeof(uint32_t));
            return;
        }
        for (int y = 0; y < visibleRows; ++y)
        {
            const uint32_t* srcRow = visibleSubPixels + static_cast<size_t>(y) * static_cast<size_t>(subWidth) + leftHalo;
            uint32_t* dstRow = dstPixels + static_cast<size_t>(globalRow + y) * static_cast<size_t>(dstStride) + rx0;
            std::memcpy(dstRow, srcRow, static_cast<size_t>(rw) * sizeof(uint32_t));
        }
    }
}
