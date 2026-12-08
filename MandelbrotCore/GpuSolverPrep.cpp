#include "GpuFractalSolverImpl.h"
#include "FractalFormulas.h"
#include "ViewportTransform.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace Mandelbrot
{
    using namespace detail;

    bool GpuFractalSolver::Impl::SyncReferenceAndBla(
        const FractalConfig& config,
        const DeepReferenceCache* cacheKey,
        const DeepReferenceState& refState,
        double cMax,
        const std::atomic<bool>* cancelToken,
        bool& outRunDeepExp)
    {
        const size_t orbitCount = static_cast<size_t>(refState.refLen) + 1;
        const bool zoomDeepExp = NeedsGpuDeepExp(config.zoom, config.width);

        if (cacheKey != perturb.uploadedCachePtr ||
            refState.orbitVersion != perturb.uploadedOrbitVersion ||
            refState.refLen > perturb.uploadedRefLen ||
            config.fractalType != perturb.uploadedType)
        {
            // Invalidate keys BEFORE potential buffer reallocation so a failed upload
            // cannot leave stale keys pointing to uninitialized VRAM.
            perturb.uploadedCachePtr = nullptr;
            perturb.uploadedOrbitVersion = 0;
            perturb.uploadedRefLen = -1;
            perturb.uploadedHasDeepExpOrbit = false;

            if (!EnsureTypedSrvBuffer(
                orbitCount, 8, DXGI_FORMAT_R32G32_FLOAT,
                perturb.orbitFastBuf, perturb.orbitFastSrv, perturb.orbitFastCapElems))
            {
                return false;
            }
            perturb.hostOrbitFast.resize(orbitCount * 2);
            for (size_t m = 0; m < orbitCount; ++m)
            {
                perturb.hostOrbitFast[m * 2 + 0] = static_cast<float>(refState.orbit[m].x);
                perturb.hostOrbitFast[m * 2 + 1] = static_cast<float>(refState.orbit[m].y);
            }
            if (!UploadBufferDiscard(perturb.orbitFastBuf.Get(), perturb.hostOrbitFast.data(), orbitCount * 8))
            {
                return false;
            }
            perturb.uploadedCachePtr = cacheKey;
            perturb.uploadedOrbitVersion = refState.orbitVersion;
            perturb.uploadedRefLen = refState.refLen;
            perturb.uploadedType = config.fractalType;
        }

        const bool blaEligible =
            config.fractalType == FractalType::Mandelbrot &&
            config.coloringMode == ColoringMode::EscapeTime &&
            config.interiorColoringMode == InteriorColoringMode::Solid;

        if (blaEligible)
        {
            if (cacheKey != perturb.uploadedBlaCachePtr ||
                refState.orbitVersion != perturb.uploadedBlaOrbitVersion ||
                refState.refLen != perturb.uploadedBlaRefLen ||
                perturb.uploadedBlaForceDeepExp != zoomDeepExp ||
                cMax > perturb.uploadedBlaCMax * (1.0 + 1e-12) ||
                cMax < perturb.uploadedBlaCMax * 0.25)
            {
                // Invalidate cached BLA keys before Build() clears the previous table so
                // cancellation or upload failure can never leave stale metadata enabled.
                perturb.uploadedBlaCachePtr = nullptr;
                perturb.uploadedBlaOrbitVersion = 0;
                perturb.uploadedBlaRefLen = -1;
                perturb.uploadedBlaCMax = 0.0;
                perturb.uploadedBlaForceDeepExp = false;
                perturb.uploadedHasBlaF32 = false;
                perturb.uploadedHasBlaExp = false;

                // Add cMax headroom so zoom-out trajectories and small pans reuse the
                // same BLA table across many frames instead of rebuilding every frame.
                const double headroomCMax = (cMax < 1e-6) ? (cMax * 1.5) : (cMax * 1.25);
                double builtCMax = headroomCMax;
                perturb.blaBuilder.Build(refState.orbit, refState.refLen, headroomCMax, cancelToken, zoomDeepExp);
                if (cancelToken && cancelToken->load(std::memory_order_relaxed))
                {
                    return false;
                }
                if (perturb.blaBuilder.numLevels < 3 && headroomCMax > cMax)
                {
                    perturb.blaBuilder.Build(refState.orbit, refState.refLen, cMax, cancelToken, zoomDeepExp);
                    builtCMax = cMax;
                    if (cancelToken && cancelToken->load(std::memory_order_relaxed))
                    {
                        return false;
                    }
                }

                if (perturb.blaBuilder.numLevels >= 3)
                {
                    if (!UploadBufferDiscard(dev.blaMetaBuf.Get(), perturb.blaBuilder.levelMeta.data(), 32 * 8))
                    {
                        return false;
                    }
                }

                perturb.uploadedBlaCachePtr = cacheKey;
                perturb.uploadedBlaOrbitVersion = refState.orbitVersion;
                perturb.uploadedBlaRefLen = refState.refLen;
                perturb.uploadedBlaCMax = builtCMax;
                perturb.uploadedBlaForceDeepExp = zoomDeepExp;
            }
        }
        else
        {
            perturb.blaBuilder.Clear();
            perturb.uploadedBlaCachePtr = nullptr;
            perturb.uploadedBlaOrbitVersion = 0;
            perturb.uploadedBlaRefLen = -1;
            perturb.uploadedBlaCMax = 0.0;
            perturb.uploadedBlaForceDeepExp = false;
            perturb.uploadedHasBlaF32 = false;
            perturb.uploadedHasBlaExp = false;
        }

        const bool hasBla = blaEligible && (perturb.blaBuilder.numLevels >= 3);
        outRunDeepExp = zoomDeepExp || (hasBla && !perturb.blaBuilder.fitsFloat32);

        if (outRunDeepExp && !perturb.uploadedHasDeepExpOrbit)
        {
            perturb.uploadedHasDeepExpOrbit = false;
            if (!EnsureStructuredSrvBuffer(
                orbitCount, sizeof(GpuOrbitPointExp),
                perturb.orbitFullBuf, perturb.orbitFullSrv, perturb.orbitFullCapElems))
            {
                return false;
            }
            perturb.hostOrbitExp.resize(orbitCount);
            for (size_t m = 0; m < orbitCount; ++m)
            {
                const double rx = refState.orbit[m].x;
                const double ry = refState.orbit[m].y;
                SplitFrexp2(rx, ry, perturb.hostOrbitExp[m].rmx, perturb.hostOrbitExp[m].rmy, perturb.hostOrbitExp[m].rExp);
                perturb.hostOrbitExp[m].pad0 = 0;
            }
            if (!UploadBufferDiscard(
                perturb.orbitFullBuf.Get(), perturb.hostOrbitExp.data(), orbitCount * sizeof(GpuOrbitPointExp)))
            {
                return false;
            }
            perturb.uploadedHasDeepExpOrbit = true;
        }

        if (hasBla)
        {
            if (outRunDeepExp)
            {
                if (!perturb.uploadedHasBlaExp)
                {
                    perturb.uploadedHasBlaExp = false;
                    if (!EnsureStructuredSrvBuffer(
                        perturb.blaBuilder.blocksExp.size(), sizeof(GpuBlaBlockExp),
                        perturb.blaExpBuf, perturb.blaExpSrv, perturb.blaExpCapElems))
                    {
                        return false;
                    }
                    if (!UploadBufferDiscard(
                        perturb.blaExpBuf.Get(),
                        perturb.blaBuilder.blocksExp.data(),
                        perturb.blaBuilder.blocksExp.size() * sizeof(GpuBlaBlockExp)))
                    {
                        return false;
                    }
                    perturb.uploadedHasBlaExp = true;
                }
            }
            else
            {
                if (!perturb.uploadedHasBlaF32)
                {
                    perturb.uploadedHasBlaF32 = false;
                    if (!EnsureStructuredSrvBuffer(
                        perturb.blaBuilder.blocksF32.size(), sizeof(GpuBlaBlockF32),
                        perturb.blaF32Buf, perturb.blaF32Srv, perturb.blaF32CapElems))
                    {
                        return false;
                    }
                    if (!UploadBufferDiscard(
                        perturb.blaF32Buf.Get(),
                        perturb.blaBuilder.blocksF32.data(),
                        perturb.blaBuilder.blocksF32.size() * sizeof(GpuBlaBlockF32)))
                    {
                        return false;
                    }
                    perturb.uploadedHasBlaF32 = true;
                }
            }
        }

        return true;
    }

    GpuFractalSolver::Impl::PrepResult GpuFractalSolver::Impl::PrepareModeAndCoords(
        const FractalConfig& config,
        const BigFloat& centerX,
        const BigFloat& centerY,
        DeepReferenceCache& referenceCache,
        const std::atomic<bool>* cancelToken,
        GpuShaderMode& outMode,
        DeepReferenceState& outRefState,
        double& outJuliaCx,
        double& outJuliaCy,
        double& outJuliaBailout2)
    {
        const int width = config.width;
        const int height = config.height;
        outJuliaCx = 0.0;
        outJuliaCy = 0.0;
        outJuliaBailout2 = 16.0;

        if (config.zoom < GpuPerturbationThreshold)
        {
            outMode = GpuShaderMode::Shallow;
            const auto vt = ViewportTransform::FromRenderConfig(config);
            const double step = vt.step;
            const double halfW = static_cast<double>(width) * 0.5;
            const double halfH = static_cast<double>(height) * 0.5;
            const double cx0 = centerX.ToDouble();
            const double cy0 = centerY.ToDouble();

            if (config.juliaSet)
            {
                outJuliaCx = config.juliaX.ToDouble();
                outJuliaCy = config.juliaY.ToDouble();
                const double baseBailout2 = EffectiveBailoutRadius2(config.coloringMode);
                outJuliaBailout2 = std::max(baseBailout2, 4.0 * std::hypot(outJuliaCx, outJuliaCy));
            }

            const bool reuseCols = perturb.hasUploadedCols && perturb.colCoordsBuf &&
                perturb.uploadedColMode == outMode && perturb.uploadedColWidth == width &&
                perturb.uploadedColOrigin == cx0 && perturb.uploadedColStep == step;
            if (!reuseCols)
            {
                perturb.hasUploadedCols = false;
                perturb.hostColCoords.resize(static_cast<size_t>(width) * 3);
                for (int x = 0; x < width; ++x)
                {
                    perturb.hostColCoords[static_cast<size_t>(x) * 3 + 0] = static_cast<float>(cx0 + ((x + 0.25) - halfW) * step);
                    perturb.hostColCoords[static_cast<size_t>(x) * 3 + 1] = static_cast<float>(cx0 + ((x + 0.50) - halfW) * step);
                    perturb.hostColCoords[static_cast<size_t>(x) * 3 + 2] = static_cast<float>(cx0 + ((x + 0.75) - halfW) * step);
                }
                if (!EnsureTypedSrvBuffer(
                        perturb.hostColCoords.size(), 4, DXGI_FORMAT_R32_FLOAT,
                        perturb.colCoordsBuf, perturb.colCoordsSrv, perturb.colCoordsCapFloats) ||
                    !UploadBufferDiscard(
                        perturb.colCoordsBuf.Get(), perturb.hostColCoords.data(),
                        perturb.hostColCoords.size() * sizeof(float)))
                {
                    return PrepResult::Fallback;
                }
                perturb.hasUploadedCols = true;
                perturb.uploadedColMode = outMode;
                perturb.uploadedColWidth = width;
                perturb.uploadedColOrigin = cx0;
                perturb.uploadedColStep = step;
            }

            perturb.hostRowCoords.resize(static_cast<size_t>(height) * 3);
            for (int y = 0; y < height; ++y)
            {
                perturb.hostRowCoords[static_cast<size_t>(y) * 3 + 0] = static_cast<float>(cy0 + (halfH - (y + 0.25)) * step);
                perturb.hostRowCoords[static_cast<size_t>(y) * 3 + 1] = static_cast<float>(cy0 + (halfH - (y + 0.50)) * step);
                perturb.hostRowCoords[static_cast<size_t>(y) * 3 + 2] = static_cast<float>(cy0 + (halfH - (y + 0.75)) * step);
            }

            if (!EnsureTypedSrvBuffer(
                    perturb.hostRowCoords.size(), 4, DXGI_FORMAT_R32_FLOAT,
                    perturb.rowCoordsBuf, perturb.rowCoordsSrv, perturb.rowCoordsCapFloats) ||
                !UploadBufferDiscard(
                    perturb.rowCoordsBuf.Get(), perturb.hostRowCoords.data(),
                    perturb.hostRowCoords.size() * sizeof(float)))
            {
                return PrepResult::Fallback;
            }
            return PrepResult::Ok;
        }

        if (!referenceCache.Ensure(config, centerX, centerY, ExecutionMode::Gpu, outRefState, cancelToken))
        {
            return (cancelToken && cancelToken->load(std::memory_order_relaxed))
                ? PrepResult::Canceled
                : PrepResult::Fallback;
        }

        const auto vt = ViewportTransform::FromRenderConfig(config);
        const double step = vt.step;
        const double maxCx = std::max(std::abs(-0.25 - outRefState.refPosX), std::abs(width - 0.75 - outRefState.refPosX)) * step;
        const double maxCy = std::max(std::abs(outRefState.refPosY + 0.25), std::abs(outRefState.refPosY - (height - 0.75))) * step;
        const double cMax = std::hypot(maxCx, maxCy);

        bool runDeepExp = false;
        if (!SyncReferenceAndBla(config, &referenceCache, outRefState, cMax, cancelToken, runDeepExp))
        {
            return (cancelToken && cancelToken->load(std::memory_order_relaxed))
                ? PrepResult::Canceled
                : PrepResult::Fallback;
        }

        if (runDeepExp)
        {
            outMode = GpuShaderMode::PerturbDeepExp;
            int stepExp = 0;
            const double stepMantD = std::frexp(step, &stepExp);

            const bool reuseCols = perturb.hasUploadedCols && perturb.colCoordsExpBuf &&
                perturb.uploadedColMode == outMode && perturb.uploadedColWidth == width &&
                perturb.uploadedColOrigin == outRefState.refPosX && perturb.uploadedColStep == step;
            if (!reuseCols)
            {
                perturb.hasUploadedCols = false;
                perturb.hostColCoordsExp.resize(static_cast<size_t>(width) * 3);
                for (int x = 0; x < width; ++x)
                {
                    SplitFrexpSigned(((x - 0.25) - outRefState.refPosX) * stepMantD, stepExp,
                        perturb.hostColCoordsExp[static_cast<size_t>(x) * 3 + 0].mant,
                        perturb.hostColCoordsExp[static_cast<size_t>(x) * 3 + 0].exp);
                    SplitFrexpSigned((static_cast<double>(x) - outRefState.refPosX) * stepMantD, stepExp,
                        perturb.hostColCoordsExp[static_cast<size_t>(x) * 3 + 1].mant,
                        perturb.hostColCoordsExp[static_cast<size_t>(x) * 3 + 1].exp);
                    SplitFrexpSigned(((x + 0.25) - outRefState.refPosX) * stepMantD, stepExp,
                        perturb.hostColCoordsExp[static_cast<size_t>(x) * 3 + 2].mant,
                        perturb.hostColCoordsExp[static_cast<size_t>(x) * 3 + 2].exp);
                }
                if (!EnsureStructuredSrvBuffer(
                        perturb.hostColCoordsExp.size(), sizeof(GpuCoordExp),
                        perturb.colCoordsExpBuf, perturb.colCoordsExpSrv, perturb.colCoordsExpCapElems) ||
                    !UploadBufferDiscard(
                        perturb.colCoordsExpBuf.Get(), perturb.hostColCoordsExp.data(),
                        perturb.hostColCoordsExp.size() * sizeof(GpuCoordExp)))
                {
                    return PrepResult::Fallback;
                }
                perturb.hasUploadedCols = true;
                perturb.uploadedColMode = outMode;
                perturb.uploadedColWidth = width;
                perturb.uploadedColOrigin = outRefState.refPosX;
                perturb.uploadedColStep = step;
            }

            perturb.hostRowCoordsExp.resize(static_cast<size_t>(height) * 3);
            for (int y = 0; y < height; ++y)
            {
                SplitFrexpSigned((outRefState.refPosY - (y - 0.25)) * stepMantD, stepExp,
                    perturb.hostRowCoordsExp[static_cast<size_t>(y) * 3 + 0].mant,
                    perturb.hostRowCoordsExp[static_cast<size_t>(y) * 3 + 0].exp);
                SplitFrexpSigned((outRefState.refPosY - static_cast<double>(y)) * stepMantD, stepExp,
                    perturb.hostRowCoordsExp[static_cast<size_t>(y) * 3 + 1].mant,
                    perturb.hostRowCoordsExp[static_cast<size_t>(y) * 3 + 1].exp);
                SplitFrexpSigned((outRefState.refPosY - (y + 0.25)) * stepMantD, stepExp,
                    perturb.hostRowCoordsExp[static_cast<size_t>(y) * 3 + 2].mant,
                    perturb.hostRowCoordsExp[static_cast<size_t>(y) * 3 + 2].exp);
            }

            if (!EnsureStructuredSrvBuffer(
                    perturb.hostRowCoordsExp.size(), sizeof(GpuCoordExp),
                    perturb.rowCoordsExpBuf, perturb.rowCoordsExpSrv, perturb.rowCoordsExpCapElems) ||
                !UploadBufferDiscard(
                    perturb.rowCoordsExpBuf.Get(), perturb.hostRowCoordsExp.data(),
                    perturb.hostRowCoordsExp.size() * sizeof(GpuCoordExp)))
            {
                return PrepResult::Fallback;
            }
        }
        else
        {
            const bool hasBla = (config.fractalType == FractalType::Mandelbrot &&
                config.coloringMode == ColoringMode::EscapeTime &&
                config.interiorColoringMode == InteriorColoringMode::Solid &&
                perturb.blaBuilder.numLevels >= 3);
            outMode = hasBla ? GpuShaderMode::PerturbLdsBla : GpuShaderMode::PerturbLds;

            const bool reuseCols = perturb.hasUploadedCols && perturb.colCoordsBuf &&
                (perturb.uploadedColMode == GpuShaderMode::PerturbLds || perturb.uploadedColMode == GpuShaderMode::PerturbLdsBla) &&
                perturb.uploadedColWidth == width &&
                perturb.uploadedColOrigin == outRefState.refPosX && perturb.uploadedColStep == step;
            if (!reuseCols)
            {
                perturb.hasUploadedCols = false;
                perturb.hostColCoords.resize(static_cast<size_t>(width) * 3);
                for (int x = 0; x < width; ++x)
                {
                    perturb.hostColCoords[static_cast<size_t>(x) * 3 + 0] = static_cast<float>(((x - 0.25) - outRefState.refPosX) * step);
                    perturb.hostColCoords[static_cast<size_t>(x) * 3 + 1] = static_cast<float>((static_cast<double>(x) - outRefState.refPosX) * step);
                    perturb.hostColCoords[static_cast<size_t>(x) * 3 + 2] = static_cast<float>(((x + 0.25) - outRefState.refPosX) * step);
                }
                if (!EnsureTypedSrvBuffer(
                        perturb.hostColCoords.size(), 4, DXGI_FORMAT_R32_FLOAT,
                        perturb.colCoordsBuf, perturb.colCoordsSrv, perturb.colCoordsCapFloats) ||
                    !UploadBufferDiscard(
                        perturb.colCoordsBuf.Get(), perturb.hostColCoords.data(),
                        perturb.hostColCoords.size() * sizeof(float)))
                {
                    return PrepResult::Fallback;
                }
                perturb.hasUploadedCols = true;
                perturb.uploadedColMode = outMode;
                perturb.uploadedColWidth = width;
                perturb.uploadedColOrigin = outRefState.refPosX;
                perturb.uploadedColStep = step;
            }

            perturb.hostRowCoords.resize(static_cast<size_t>(height) * 3);
            for (int y = 0; y < height; ++y)
            {
                perturb.hostRowCoords[static_cast<size_t>(y) * 3 + 0] = static_cast<float>((outRefState.refPosY - (y - 0.25)) * step);
                perturb.hostRowCoords[static_cast<size_t>(y) * 3 + 1] = static_cast<float>((outRefState.refPosY - static_cast<double>(y)) * step);
                perturb.hostRowCoords[static_cast<size_t>(y) * 3 + 2] = static_cast<float>((outRefState.refPosY - (y + 0.25)) * step);
            }

            if (!EnsureTypedSrvBuffer(
                    perturb.hostRowCoords.size(), 4, DXGI_FORMAT_R32_FLOAT,
                    perturb.rowCoordsBuf, perturb.rowCoordsSrv, perturb.rowCoordsCapFloats) ||
                !UploadBufferDiscard(
                    perturb.rowCoordsBuf.Get(), perturb.hostRowCoords.data(),
                    perturb.hostRowCoords.size() * sizeof(float)))
            {
                return PrepResult::Fallback;
            }
        }

        return PrepResult::Ok;
    }

    bool GpuFractalSolver::Impl::UploadFractalCb(
        GpuShaderMode mode,
        const FractalConfig& config,
        const DeepReferenceState& refState,
        double juliaCx,
        double juliaCy,
        double juliaBailout2,
        uint32_t rowOffset,
        uint32_t outRowOffset,
        uint32_t subTotal,
        uint32_t stageIterLimit,
        uint32_t heightLimit,
        uint32_t subRayOffset,
        const GpuSkipRect* primSkipRect)
    {
        const uint32_t effectiveHeight = (heightLimit > 0u)
            ? std::min<uint32_t>(heightLimit, static_cast<uint32_t>(config.height))
            : static_cast<uint32_t>(config.height);

        uint32_t skipX0 = 0u, skipY0 = 0u, skipX1 = 0u, skipY1 = 0u;
        if (primSkipRect && primSkipRect->IsValid())
        {
            const int cx0 = std::clamp(primSkipRect->x0, 0, config.width);
            const int cx1 = std::clamp(primSkipRect->x1, 0, config.width);
            const int cy0 = std::clamp(primSkipRect->y0, 0, static_cast<int>(effectiveHeight));
            const int cy1 = std::clamp(primSkipRect->y1, 0, static_cast<int>(effectiveHeight));
            if (cx0 < cx1 && cy0 < cy1)
            {
                skipX0 = static_cast<uint32_t>(cx0);
                skipY0 = static_cast<uint32_t>(cy0);
                skipX1 = static_cast<uint32_t>(cx1);
                skipY1 = static_cast<uint32_t>(cy1);
            }
        }

        const float logDemRefStepF = static_cast<float>(ComputeDemLogRefStep(config));
        const uint32_t interiorModeU = static_cast<uint32_t>(config.interiorColoringMode);

        switch (mode)
        {
        case GpuShaderMode::Shallow:
        {
            ShallowCb cb{};
            cb.width = static_cast<uint32_t>(config.width);
            cb.height = effectiveHeight;
            cb.maxIter = static_cast<uint32_t>(config.maxIterations);
            cb.smoothFlag = config.smooth ? 1u : 0u;
            cb.fractalType = static_cast<uint32_t>(config.fractalType);
            cb.juliaFlag = config.juliaSet ? 1u : 0u;
            cb.rowOffset = rowOffset;
            cb.subpixelTotal = subTotal;
            cb.juliaCx = static_cast<float>(juliaCx);
            cb.juliaCy = static_cast<float>(juliaCy);
            cb.bailout2 = static_cast<float>(juliaBailout2);
            cb.logDemRefStep = logDemRefStepF;
            cb.outRowOffset = outRowOffset;
            cb.coloringMode = static_cast<uint32_t>(config.coloringMode);
            cb.interiorMode = interiorModeU;
            cb.skipX0 = skipX0;
            cb.skipY0 = skipY0;
            cb.skipX1 = skipX1;
            cb.skipY1 = skipY1;
            return UploadBufferDiscard(dev.constantBuffer.Get(), &cb, sizeof(cb));
        }
        case GpuShaderMode::PerturbLds:
        {
            PerturbLdsCb cb{};
            cb.width = static_cast<uint32_t>(config.width);
            cb.height = effectiveHeight;
            cb.maxIter = static_cast<uint32_t>(config.maxIterations);
            cb.refLen = static_cast<uint32_t>(refState.refLen);
            cb.fractalType = static_cast<uint32_t>(config.fractalType);
            cb.smoothFlag = config.smooth ? 1u : 0u;
            cb.checkCardioid = (config.fractalType == FractalType::Mandelbrot &&
                                config.interiorColoringMode == InteriorColoringMode::Solid &&
                                config.zoom < 1e6) ? 1u : 0u;
            const double clampedZoom = ClampRenderZoom(config.zoom);
            const double step = (config.width > 0) ? ((3.0 / clampedZoom) / static_cast<double>(config.width)) : 0.0;
            cb.needScaleCheck = (step < 1e-16 || config.zoom >= 1e13) ? 1u : 0u;
            cb.rowOffset = rowOffset;
            cb.subpixelTotal = subTotal;
            cb.refCx = static_cast<float>(refState.refCxDouble);
            cb.refCy = static_cast<float>(refState.refCyDouble);
            cb.outRowOffset = outRowOffset;
            cb.coloringMode = static_cast<uint32_t>(config.coloringMode);
            cb.interiorMode = interiorModeU;
            cb.logDemRefStep = logDemRefStepF;
            cb.skipX0 = skipX0;
            cb.skipY0 = skipY0;
            cb.skipX1 = skipX1;
            cb.skipY1 = skipY1;
            return UploadBufferDiscard(dev.constantBuffer.Get(), &cb, sizeof(cb));
        }
        case GpuShaderMode::PerturbLdsBla:
        {
            PerturbLdsBlaCb cb{};
            cb.width = static_cast<uint32_t>(config.width);
            cb.height = effectiveHeight;
            cb.maxIter = static_cast<uint32_t>(config.maxIterations);
            cb.refLen = static_cast<uint32_t>(refState.refLen);
            cb.smoothFlag = config.smooth ? 1u : 0u;
            cb.blaNumLevels = perturb.blaBuilder.numLevels;
            cb.rowOffset = rowOffset;
            cb.subpixelTotal = subTotal;
            cb.blaMaxRadius = static_cast<float>(perturb.blaBuilder.maxRadD);
            cb.refCx = static_cast<float>(refState.refCxDouble);
            cb.refCy = static_cast<float>(refState.refCyDouble);
            cb.checkCardioid = (config.zoom < 1e6) ? 1u : 0u;
            cb.outRowOffset = outRowOffset;
            cb.stageIterLimit = (stageIterLimit > 0u) ? stageIterLimit : cb.maxIter;
            cb.subRayOffset = subRayOffset;
            cb.skipX0 = skipX0;
            cb.skipY0 = skipY0;
            cb.skipX1 = skipX1;
            cb.skipY1 = skipY1;
            return UploadBufferDiscard(dev.constantBuffer.Get(), &cb, sizeof(cb));
        }
        case GpuShaderMode::PerturbDeepExp:
        default:
        {
            const bool useBla = (config.fractalType == FractalType::Mandelbrot && perturb.blaBuilder.numLevels >= 3);
            PerturbDeepExpCb cb{};
            cb.width = static_cast<uint32_t>(config.width);
            cb.height = effectiveHeight;
            cb.maxIter = static_cast<uint32_t>(config.maxIterations);
            cb.refLen = static_cast<uint32_t>(refState.refLen);
            cb.smoothFlag = config.smooth ? 1u : 0u;
            cb.useBla = useBla ? 1u : 0u;
            cb.blaNumLevels = perturb.blaBuilder.numLevels;
            cb.rowOffset = rowOffset;
            cb.subpixelTotal = subTotal;
            cb.blaMaxRadMant = perturb.blaBuilder.maxRadMant;
            cb.blaMaxRadExp = perturb.blaBuilder.maxRadExp;
            cb.refCx = static_cast<float>(refState.refCxDouble);
            cb.refCy = static_cast<float>(refState.refCyDouble);
            cb.outRowOffset = outRowOffset;
            cb.stageIterLimit = (stageIterLimit > 0u) ? stageIterLimit : cb.maxIter;
            cb.subRayOffset = subRayOffset;
            cb.skipX0 = skipX0;
            cb.skipY0 = skipY0;
            cb.skipX1 = skipX1;
            cb.skipY1 = skipY1;
            return UploadBufferDiscard(dev.constantBuffer.Get(), &cb, sizeof(cb));
        }
        }
    }

    void GpuFractalSolver::Impl::BindFractalSrvs(
        GpuShaderMode mode,
        ID3D11ShaderResourceView* activeSubIdxSrv,
        ID3D11ShaderResourceView* activeSubCountSrv,
        ID3D11ShaderResourceView* subpixelPixelsSrv)
    {
        ID3D11ShaderResourceView* srvs[9]{};
        switch (mode)
        {
        case GpuShaderMode::Shallow:
            srvs[0] = perturb.colCoordsSrv.Get();
            srvs[1] = perturb.rowCoordsSrv.Get();
            srvs[4] = activeSubIdxSrv;
            break;
        case GpuShaderMode::PerturbLds:
            srvs[0] = perturb.orbitFastSrv.Get();
            srvs[1] = perturb.colCoordsSrv.Get();
            srvs[2] = perturb.rowCoordsSrv.Get();
            srvs[4] = activeSubIdxSrv;
            break;
        case GpuShaderMode::PerturbLdsBla:
            srvs[0] = perturb.orbitFastSrv.Get();
            srvs[1] = perturb.colCoordsSrv.Get();
            srvs[2] = perturb.rowCoordsSrv.Get();
            srvs[3] = perturb.blaF32Srv.Get();
            srvs[4] = dev.blaMetaSrv.Get();
            srvs[5] = activeSubIdxSrv;
            break;
        case GpuShaderMode::PerturbDeepExp:
            srvs[0] = perturb.orbitFastSrv.Get();
            srvs[1] = perturb.orbitFullSrv.Get();
            srvs[2] = perturb.colCoordsExpSrv.Get();
            srvs[3] = perturb.rowCoordsExpSrv.Get();
            srvs[4] = perturb.blaExpSrv.Get();
            srvs[5] = dev.blaMetaSrv.Get();
            srvs[6] = activeSubIdxSrv;
            break;
        }
        srvs[7] = activeSubCountSrv;
        srvs[8] = subpixelPixelsSrv;
        dev.context->CSSetShaderResources(0, 9, srvs);
    }

    bool GpuFractalSolver::Impl::DispatchMultiPassResumeLoop(
        GpuShaderMode mode,
        const FractalConfig& config,
        const DeepReferenceState& refState,
        double juliaCx,
        double juliaCy,
        double juliaBailout2,
        ID3D11ComputeShader* csActiveInd,
        ID3D11ComputeShader* csResume,
        uint32_t stage0Limit,
        bool isSubpixelPass,
        uint32_t subRayOffset,
        bool flushEveryStage,
        const std::atomic<bool>* cancelToken,
        bool& outCanceled)
    {
        outCanceled = false;
        auto canceled = [&] { return cancelToken && cancelToken->load(std::memory_order_relaxed); };
        const UINT zeros[4]{ 0, 0, 0, 0 };
        const uint32_t maxIterU = static_cast<uint32_t>(config.maxIterations);
        const uint32_t resumeGroupThreads = (mode == GpuShaderMode::PerturbLdsBla) ? 512u : 256u;

        PostProcessCb activeIndCb{};
        activeIndCb.subGroupThreads = resumeGroupThreads;

        int activeIn = 0;
        uint32_t prevLimit = stage0Limit;
        uint32_t stageStep = 3072u;
        uint32_t stageIdx = 0u;
        while (prevLimit < maxIterU)
        {
            if (canceled())
            {
                UnbindComputeResources();
                outCanceled = true;
                return true;
            }
            const uint32_t nextLimit = std::min<uint32_t>(maxIterU, prevLimit + stageStep);
            const bool isFinalStage = (nextLimit >= maxIterU);
            const int activeOut = 1 - activeIn;

            // Build DispatchIndirect args for surviving active pixels/rays.
            UnbindComputeResources();
            if (!UploadBufferDiscard(dev.constantBuffer.Get(), &activeIndCb, sizeof(activeIndCb)))
            {
                return false;
            }
            ID3D11UnorderedAccessView* indUavs[6]{ dev.indirectArgsUav.Get(), nullptr, nullptr, nullptr, nullptr, nullptr };
            dev.context->CSSetUnorderedAccessViews(0, 6, indUavs, nullptr);
            ID3D11ShaderResourceView* indSrvs[9]{};
            indSrvs[5] = buffers.activeCountSrv[activeIn].Get();
            dev.context->CSSetShaderResources(0, 9, indSrvs);
            dev.context->CSSetShader(csActiveInd, nullptr, 0);
            dev.context->Dispatch(1, 1, 1);

            // Resume only surviving pixels/rays in densely packed warps.
            UnbindComputeResources();
            if (!isFinalStage)
            {
                dev.context->ClearUnorderedAccessViewUint(buffers.activeCountUav[activeOut].Get(), zeros);
            }

            BindFractalSrvs(
                mode,
                buffers.activeIdxSrv[activeIn].Get(),
                buffers.activeCountSrv[activeIn].Get(),
                isSubpixelPass ? buffers.gpuSubIdxSrv.Get() : nullptr);
            ID3D11UnorderedAccessView* resumeUavs[6]{
                isSubpixelPass ? nullptr : buffers.outItersUav.Get(),
                isSubpixelPass ? buffers.subOutUav.Get() : nullptr,
                buffers.activeStateUav.Get(),
                isFinalStage ? nullptr : buffers.activeIdxUav[activeOut].Get(),
                isFinalStage ? nullptr : buffers.activeCountUav[activeOut].Get(),
                buffers.activeCycleUav.Get()
            };
            dev.context->CSSetUnorderedAccessViews(0, 6, resumeUavs, nullptr);
            dev.context->CSSetShader(csResume, nullptr, 0);

            if (!UploadFractalCb(
                mode, config, refState, juliaCx, juliaCy, juliaBailout2,
                0u, 0u, 0u, nextLimit, 0u, subRayOffset))
            {
                UnbindComputeResources();
                return false;
            }
            dev.context->DispatchIndirect(dev.indirectArgsBuf.Get(), 0);
            if (isFinalStage ||
                (flushEveryStage && ((stageIdx & 1u) == 0u || stageStep >= 8192u)) ||
                (!flushEveryStage && stageStep >= 12288u))
            {
                dev.context->Flush();
            }

            activeIn = activeOut;
            prevLimit = nextLimit;
            stageStep = (stageStep < 8192u) ? 8192u : 12288u;
            ++stageIdx;
        }
        return true;
    }

    bool GpuFractalSolver::Impl::DispatchGpuSubpixelPass(
        GpuShaderMode mode,
        const FractalConfig& config,
        const DeepReferenceState& refState,
        double juliaCx,
        double juliaCy,
        double juliaBailout2,
        const PostProcessCb& postCb,
        const std::atomic<bool>* cancelToken,
        bool& outCanceled)
    {
        outCanceled = false;
        auto canceled = [&] { return cancelToken && cancelToken->load(std::memory_order_relaxed); };

        ID3D11ComputeShader* csDetect = EnsureShader(GpuShaderId::PostDetect);
        ID3D11ComputeShader* csBuildInd = EnsureShader(GpuShaderId::PostBuildIndirect);
        if (!csDetect || !csBuildInd)
        {
            return false;
        }

        const UINT zeros[4]{ 0, 0, 0, 0 };
        dev.context->ClearUnorderedAccessViewUint(buffers.subCounterUav.Get(), zeros);

        ID3D11UnorderedAccessView* detectUavs[3]{
            buffers.gpuSubIdxUav.Get(),
            buffers.pixelSubInfoUav.Get(),
            buffers.subCounterUav.Get()
        };
        dev.context->CSSetUnorderedAccessViews(0, 3, detectUavs, nullptr);
        ID3D11ShaderResourceView* detectSrvs[9]{ buffers.outItersSrv.Get() };
        dev.context->CSSetShaderResources(0, 9, detectSrvs);

        if (!UploadBufferDiscard(dev.constantBuffer.Get(), &postCb, sizeof(postCb)))
        {
            UnbindComputeResources();
            return false;
        }
        dev.context->CSSetShader(csDetect, nullptr, 0);
        dev.context->Dispatch(
            static_cast<UINT>((postCb.width + 15u) / 16u),
            static_cast<UINT>((postCb.visibleRows + 15u) / 16u),
            1);

        const uint32_t maxIterU = static_cast<uint32_t>(config.maxIterations);
        const size_t visiblePixels = static_cast<size_t>(postCb.width) * static_cast<size_t>(postCb.visibleRows);
        const size_t maxSubRays = visiblePixels * 4;
        const size_t batchCap = std::clamp<size_t>(movie.multiPassSubpixelBatchLimit, 1, kMaxMultiPassSubRays);
        const size_t allocRays = std::min(maxSubRays, batchCap);

        ID3D11ComputeShader* csSubStage0 = nullptr;
        ID3D11ComputeShader* csActiveInd = nullptr;
        ID3D11ComputeShader* csSubResume = nullptr;
        const bool useMultiPassSub =
            movie.multiPassSubpixelsEnabled &&
            (mode == GpuShaderMode::PerturbLdsBla || mode == GpuShaderMode::PerturbDeepExp) &&
            maxIterU > kMultiPassMinMaxIter &&
            allocRays > 0 &&
            EnsureStructuredUavBuffer(
                allocRays, sizeof(GpuPerturbState),
                buffers.activeStateBuf, buffers.activeStateUav, buffers.activeStateCapElems) &&
            EnsureStructuredUavBuffer(
                allocRays, sizeof(GpuPerturbCycleState),
                buffers.activeCycleBuf, buffers.activeCycleUav, buffers.activeCycleCapElems) &&
            EnsureTypedUavSrvBuffer(
                allocRays, sizeof(uint32_t), DXGI_FORMAT_R32_UINT,
                buffers.activeIdxBuf[0], buffers.activeIdxUav[0], buffers.activeIdxSrv[0], buffers.activeIdxCapElems[0]) &&
            EnsureTypedUavSrvBuffer(
                allocRays, sizeof(uint32_t), DXGI_FORMAT_R32_UINT,
                buffers.activeIdxBuf[1], buffers.activeIdxUav[1], buffers.activeIdxSrv[1], buffers.activeIdxCapElems[1]) &&
            (csSubStage0 = EnsureShader(
                (mode == GpuShaderMode::PerturbLdsBla) ? GpuShaderId::LdsBlaSubStage0 : GpuShaderId::DeepExpSubStage0)) != nullptr &&
            (csActiveInd = EnsureShader(GpuShaderId::PostBuildActiveIndirect)) != nullptr &&
            (csSubResume = EnsureShader(
                (mode == GpuShaderMode::PerturbLdsBla) ? GpuShaderId::LdsBlaSubResume : GpuShaderId::DeepExpSubResume)) != nullptr;

        if (useMultiPassSub)
        {
            const uint32_t stage0Limit = std::min<uint32_t>(1024u, maxIterU);

            for (size_t batchOffset = 0; batchOffset < maxSubRays; batchOffset += batchCap)
            {
                if (canceled())
                {
                    UnbindComputeResources();
                    outCanceled = true;
                    return true;
                }

                const uint32_t batchLimit = static_cast<uint32_t>(std::min(batchCap, maxSubRays - batchOffset));
                const uint32_t batchOffsetU = static_cast<uint32_t>(batchOffset);

                PostProcessCb batchPostCb = postCb;
                batchPostCb.subRayOffset = batchOffsetU;
                batchPostCb.subRayLimit = batchLimit;

                // Build Stage-0 DispatchIndirect thread-group count for this ray batch.
                UnbindComputeResources();
                if (!UploadBufferDiscard(dev.constantBuffer.Get(), &batchPostCb, sizeof(batchPostCb)))
                {
                    return false;
                }
                ID3D11UnorderedAccessView* buildIndUavs[6]{ dev.indirectArgsUav.Get(), nullptr, nullptr, nullptr, nullptr, nullptr };
                dev.context->CSSetUnorderedAccessViews(0, 6, buildIndUavs, nullptr);
                ID3D11ShaderResourceView* buildIndSrvs[9]{};
                buildIndSrvs[5] = buffers.subCounterSrv.Get();
                dev.context->CSSetShaderResources(0, 9, buildIndSrvs);
                dev.context->CSSetShader(csBuildInd, nullptr, 0);
                dev.context->Dispatch(1, 1, 1);

                // Stage 0: evaluate 0..stage0Limit and compact surviving boundary rays into activeIdxBuf[0].
                UnbindComputeResources();
                dev.context->ClearUnorderedAccessViewUint(buffers.activeCountUav[0].Get(), zeros);

                BindFractalSrvs(mode, buffers.gpuSubIdxSrv.Get(), buffers.subCounterSrv.Get(), nullptr);
                ID3D11UnorderedAccessView* stage0Uavs[6]{
                    nullptr,
                    buffers.subOutUav.Get(),
                    buffers.activeStateUav.Get(),
                    buffers.activeIdxUav[0].Get(),
                    buffers.activeCountUav[0].Get(),
                    buffers.activeCycleUav.Get()
                };
                dev.context->CSSetUnorderedAccessViews(0, 6, stage0Uavs, nullptr);
                dev.context->CSSetShader(csSubStage0, nullptr, 0);

                if (!UploadFractalCb(
                    mode, config, refState, juliaCx, juliaCy, juliaBailout2,
                    0u, 0u, batchLimit, stage0Limit, 0u, batchOffsetU))
                {
                    UnbindComputeResources();
                    return false;
                }
                dev.context->DispatchIndirect(dev.indirectArgsBuf.Get(), 0);

                const bool flushEveryStage = (batchOffset == 0);
                if (!DispatchMultiPassResumeLoop(
                    mode, config, refState, juliaCx, juliaCy, juliaBailout2,
                    csActiveInd, csSubResume, stage0Limit, true, batchOffsetU,
                    flushEveryStage, cancelToken, outCanceled))
                {
                    return false;
                }
                if (outCanceled)
                {
                    return true;
                }
            }

            UnbindComputeResources();
            return true;
        }

        // Single-pass fallback: build DispatchIndirect thread-group count from compacted boundary counter.
        UnbindComputeResources();
        PostProcessCb singlePostCb = postCb;
        singlePostCb.subRayOffset = 0u;
        singlePostCb.subRayLimit = 0u;
        if (!UploadBufferDiscard(dev.constantBuffer.Get(), &singlePostCb, sizeof(singlePostCb)))
        {
            return false;
        }
        ID3D11UnorderedAccessView* buildIndUavs[3]{ dev.indirectArgsUav.Get(), nullptr, nullptr };
        dev.context->CSSetUnorderedAccessViews(0, 3, buildIndUavs, nullptr);
        ID3D11ShaderResourceView* buildIndSrvs[9]{};
        buildIndSrvs[5] = buffers.subCounterSrv.Get();
        dev.context->CSSetShaderResources(0, 9, buildIndSrvs);
        dev.context->CSSetShader(csBuildInd, nullptr, 0);
        dev.context->Dispatch(1, 1, 1);

        // Evaluate 4x subpixels directly on GPU via DispatchIndirect (zero CPU round-trip).
        UnbindComputeResources();
        ID3D11UnorderedAccessView* subUavs[3]{ nullptr, buffers.subOutUav.Get(), nullptr };
        dev.context->CSSetUnorderedAccessViews(0, 3, subUavs, nullptr);
        BindFractalSrvs(mode, buffers.gpuSubIdxSrv.Get(), buffers.subCounterSrv.Get(), nullptr);

        if (!UploadFractalCb(
            mode, config, refState, juliaCx, juliaCy, juliaBailout2,
            0u, 0u, kIndirectSubpixelSentinel) ||
            !SetSubpixelShader(mode))
        {
            UnbindComputeResources();
            return false;
        }
        dev.context->DispatchIndirect(dev.indirectArgsBuf.Get(), 0);
        UnbindComputeResources();
        return true;
    }

    bool GpuFractalSolver::Impl::ReadbackBuffer(
        ID3D11Buffer* srcBuf,
        ID3D11Buffer* stagingBuf,
        void* dst,
        size_t bytes) noexcept
    {
        if (!srcBuf || !stagingBuf || !dst || bytes == 0)
        {
            return false;
        }
        D3D11_BOX box{ 0, 0, 0, static_cast<UINT>(bytes), 1, 1 };
        dev.context->CopySubresourceRegion(stagingBuf, 0, 0, 0, 0, srcBuf, 0, &box);

        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(dev.context->Map(stagingBuf, 0, D3D11_MAP_READ, 0, &mapped)))
        {
            CheckDeviceLost();
            return false;
        }
        std::memcpy(dst, mapped.pData, bytes);
        dev.context->Unmap(stagingBuf, 0);
        return true;
    }

    void GpuFractalSolver::PrepareReference(
        const FractalConfig& config,
        DeepReferenceCache& referenceCache,
        const std::atomic<bool>* cancelToken)
    {
        if (!m_impl || config.juliaSet || config.zoom < GpuPerturbationThreshold)
        {
            return;
        }

        std::lock_guard lock(m_impl->dev.mutex);
        if (!m_impl->TryRecoverDeviceLocked() || !m_impl->CanSupportConfig(config))
        {
            return;
        }

        DeepReferenceState refState{};
        if (!referenceCache.Ensure(config, config.hpCenterX, config.hpCenterY, ExecutionMode::Gpu, refState, cancelToken))
        {
            return;
        }

        const auto vt = ViewportTransform::FromRenderConfig(config);
        const double step = vt.step;
        const double maxCx = std::max(std::abs(-0.25 - refState.refPosX), std::abs(config.width - 0.75 - refState.refPosX)) * step;
        const double maxCy = std::max(std::abs(refState.refPosY + 0.25), std::abs(refState.refPosY - (config.height - 0.75))) * step;
        const double cMax = std::hypot(maxCx, maxCy);

        bool unusedRunDeepExp = false;
        m_impl->SyncReferenceAndBla(config, &referenceCache, refState, cMax, cancelToken, unusedRunDeepExp);
    }
}
