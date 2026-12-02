#include "GpuFractalSolverImpl.h"
#include "ColorTheme.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

namespace Mandelbrot
{
    using namespace detail;

    bool GpuFractalSolver::BeginMovieFrame(int width, int height, bool enableShutterBlur, bool allowFullFrameAccum)
    {
        if (!m_impl || width <= 0 || height <= 0)
        {
            return false;
        }

        std::lock_guard lock(m_impl->dev.mutex);
        if (!m_impl->TryRecoverDeviceLocked())
        {
            return false;
        }
        m_impl->movie.ResetActiveFrame();
        m_impl->movie.lastMovieFrameUsedFullAccum = false;

        const size_t totalPixels = static_cast<size_t>(width) * static_cast<size_t>(height);
        if (allowFullFrameAccum && totalPixels <= m_impl->movie.fullFrameAccumMaxPixels)
        {
            if (!m_impl->EnsureStructuredUavSrvBuffer(
                    totalPixels, sizeof(uint32_t),
                    m_impl->movie.accumPixelsBuf, m_impl->movie.accumPixelsUav,
                    m_impl->movie.accumPixelsSrv, m_impl->movie.accumPixelsCapElems) ||
                (enableShutterBlur && !m_impl->EnsureStructuredUavBuffer(
                    totalPixels, sizeof(uint32_t),
                    m_impl->movie.shutterPixelsBuf, m_impl->movie.shutterPixelsUav,
                    m_impl->movie.shutterPixelsCapElems)) ||
                !m_impl->EnsureStagingReadBuffer(
                    totalPixels * sizeof(uint32_t),
                    m_impl->movie.accumPixelsStaging, m_impl->movie.accumPixelsStagingCapBytes))
            {
                return false;
            }
            m_impl->movie.movieFullFrameAccum = true;
            m_impl->movie.lastMovieFrameUsedFullAccum = true;
            m_impl->movie.movieShutterBlur = enableShutterBlur;
            m_impl->movie.movieFrameWidth = width;
            m_impl->movie.movieFrameHeight = height;
        }
        return true;
    }

    bool GpuFractalSolver::RenderMovieBand(
        const FractalConfig& bandConfig,
        const BigFloat& centerX,
        const BigFloat& centerY,
        DeepReferenceCache& referenceCache,
        int topHalo,
        int visibleRows,
        int destRowOffset,
        const GpuMovieColorParams& colorParams,
        uint32_t* ioBandPixels,
        const std::atomic<bool>* cancelToken,
        const GpuBandSkipRect* bandSkip)
    {
        if (!m_impl || bandConfig.maxIterations <= 0 || visibleRows <= 0 || topHalo < 0 || destRowOffset < 0)
        {
            return false;
        }

        const int width = bandConfig.width;
        const int bandHeight = bandConfig.height;
        if (width <= 0 || bandHeight <= 0 || topHalo + visibleRows > bandHeight || !colorParams.lutData)
        {
            return false;
        }

        std::lock_guard lock(m_impl->dev.mutex);
        if (!m_impl->TryRecoverDeviceLocked() || !m_impl->CanSupportConfig(bandConfig))
        {
            return false;
        }
        if (!m_impl->movie.movieFullFrameAccum && !ioBandPixels)
        {
            return false;
        }

        auto canceled = [&] { return cancelToken && cancelToken->load(std::memory_order_relaxed); };
        if (canceled())
        {
            return false;
        }

        if (!m_impl->EnsurePaletteLutUploaded(colorParams.lutData))
        {
            return false;
        }

        GpuShaderMode mode = GpuShaderMode::Shallow;
        DeepReferenceState refState{};
        double juliaCx = 0.0, juliaCy = 0.0, juliaBailout2 = 16.0;

        if (m_impl->PrepareModeAndCoords(
                bandConfig, centerX, centerY, referenceCache, cancelToken,
                mode, refState, juliaCx, juliaCy, juliaBailout2) != Impl::PrepResult::Ok)
        {
            return false;
        }

        const size_t bandPixels = static_cast<size_t>(width) * static_cast<size_t>(bandHeight);
        const size_t visiblePixels = static_cast<size_t>(width) * static_cast<size_t>(visibleRows);

        if (!m_impl->EnsureStructuredUavSrvBuffer(
                bandPixels, sizeof(float),
                m_impl->buffers.outItersBuf, m_impl->buffers.outItersUav,
                m_impl->buffers.outItersSrv, m_impl->buffers.outItersCapElems) ||
            !m_impl->EnsureTypedUavSrvBuffer(
                visiblePixels, sizeof(uint32_t), DXGI_FORMAT_R32_UINT,
                m_impl->buffers.gpuSubIdxBuf, m_impl->buffers.gpuSubIdxUav,
                m_impl->buffers.gpuSubIdxSrv, m_impl->buffers.gpuSubIdxCapElems) ||
            !m_impl->EnsureStructuredUavSrvBuffer(
                visiblePixels, sizeof(GpuPixelSubInfo),
                m_impl->buffers.pixelSubInfoBuf, m_impl->buffers.pixelSubInfoUav,
                m_impl->buffers.pixelSubInfoSrv, m_impl->buffers.pixelSubInfoCapElems) ||
            !m_impl->EnsureStructuredUavSrvBuffer(
                visiblePixels * 4, sizeof(float),
                m_impl->buffers.subOutBuf, m_impl->buffers.subOutUav,
                m_impl->buffers.subOutSrv, m_impl->buffers.subOutCapFloats))
        {
            return false;
        }

        if (m_impl->movie.movieFullFrameAccum)
        {
            if (width != m_impl->movie.movieFrameWidth ||
                destRowOffset + visibleRows > m_impl->movie.movieFrameHeight ||
                static_cast<size_t>(destRowOffset + visibleRows) * static_cast<size_t>(width) > m_impl->movie.accumPixelsCapElems)
            {
                return false;
            }
        }
        else
        {
            if (!m_impl->EnsureStructuredUavSrvBuffer(
                    visiblePixels, sizeof(uint32_t),
                    m_impl->movie.accumPixelsBuf, m_impl->movie.accumPixelsUav,
                    m_impl->movie.accumPixelsSrv, m_impl->movie.accumPixelsCapElems) ||
                !m_impl->EnsureStagingReadBuffer(
                    visiblePixels * sizeof(uint32_t),
                    m_impl->movie.accumPixelsStaging, m_impl->movie.accumPixelsStagingCapBytes))
            {
                return false;
            }
        }

        ID3D11Buffer* cbs[]{ m_impl->dev.constantBuffer.Get() };
        m_impl->dev.context->CSSetConstantBuffers(0, 1, cbs);
        m_impl->UnbindComputeResources();

        // Clamp visible skip rect first, then enforce the 1-px primary halo inset invariant against
        // every non-border edge of `visible` so CSDetectBoundaries never reads skipped OutIters.
        GpuSkipRect visSkip{};
        GpuSkipRect primSkip{};
        if (bandSkip && bandSkip->visible.IsValid())
        {
            const int vx0 = std::clamp(bandSkip->visible.x0, 0, width);
            const int vx1 = std::clamp(bandSkip->visible.x1, 0, width);
            const int vy0 = std::clamp(bandSkip->visible.y0, 0, visibleRows);
            const int vy1 = std::clamp(bandSkip->visible.y1, 0, visibleRows);
            if (vx0 < vx1 && vy0 < vy1)
            {
                visSkip = { vx0, vy0, vx1, vy1 };
                if (bandSkip->primary.IsValid())
                {
                    const int minPrimX = (vx0 > 0) ? (vx0 + 1) : 0;
                    const int maxPrimX = (vx1 < width) ? (vx1 - 1) : width;
                    const int minPrimY = (vy0 > 0) ? (topHalo + vy0 + 1) : 0;
                    const int maxPrimY = (vy1 < visibleRows) ? (topHalo + vy1 - 1) : bandHeight;
                    if (minPrimX < maxPrimX && minPrimY < maxPrimY)
                    {
                        const int px0 = std::clamp(bandSkip->primary.x0, minPrimX, maxPrimX);
                        const int px1 = std::clamp(bandSkip->primary.x1, minPrimX, maxPrimX);
                        const int py0 = std::clamp(bandSkip->primary.y0, minPrimY, maxPrimY);
                        const int py1 = std::clamp(bandSkip->primary.y1, minPrimY, maxPrimY);
                        if (px0 < px1 && py0 < py1)
                        {
                            primSkip = { px0, py0, px1, py1 };
                        }
                    }
                }
            }
        }

        // Step A: Evaluate primary center pixels across the band (including halo rows) into OutIters in VRAM
        const GpuSkipRect* primSkipPtr = primSkip.IsValid() ? &primSkip : nullptr;
        bool primaryCanceled = false;
        if (!m_impl->DispatchPrimaryPass(
                mode, bandConfig, refState, juliaCx, juliaCy, juliaBailout2,
                cancelToken, primaryCanceled, primSkipPtr) || primaryCanceled)
        {
            return false;
        }

        // Steps B-D: GPU 3x3 boundary detection, indirect-args build, and 4x subpixel evaluation
        PostProcessCb postCb{};
        postCb.width = static_cast<uint32_t>(width);
        postCb.bandHeight = static_cast<uint32_t>(bandHeight);
        postCb.visibleRows = static_cast<uint32_t>(visibleRows);
        postCb.topHalo = static_cast<uint32_t>(topHalo);
        postCb.destRowOffset = m_impl->movie.movieFullFrameAccum ? static_cast<uint32_t>(destRowOffset) : 0u;
        postCb.fractalType = static_cast<uint32_t>(bandConfig.fractalType);
        postCb.smoothFlag = bandConfig.smooth ? 1u : 0u;
        postCb.invertFlag = colorParams.invert ? 1u : 0u;
        postCb.frequency = colorParams.frequency;
        postCb.phaseOffset = colorParams.phaseOffset;
        postCb.interiorColor = colorParams.interiorColor;
        postCb.avgRgb = colorParams.avgRgb;
        postCb.subGroupThreads =
            (mode == GpuShaderMode::PerturbLds || mode == GpuShaderMode::PerturbLdsBla) ? 512u : 256u;
        postCb.keyframeOversampled = colorParams.keyframeOversampled ? 1u : 0u;
        if (visSkip.IsValid())
        {
            postCb.skipX0 = static_cast<uint32_t>(visSkip.x0);
            postCb.skipY0 = static_cast<uint32_t>(visSkip.y0);
            postCb.skipX1 = static_cast<uint32_t>(visSkip.x1);
            postCb.skipY1 = static_cast<uint32_t>(visSkip.y1);
        }
        postCb.lightDirX = colorParams.lightDirX;
        postCb.lightDirY = colorParams.lightDirY;
        postCb.lightDirZ = colorParams.lightDirZ;
        postCb.lightStrength = (std::isfinite(colorParams.lightStrength) && colorParams.lightStrength > 0.0f)
            ? std::clamp(colorParams.lightStrength, 0.0f, DirectionalLightingParams::MaxStrength)
            : 0.0f;
        postCb.filterPaletteFlag = 0u;
        const bool useHist = (colorParams.histCdfData != nullptr &&
            std::isfinite(colorParams.histMin) &&
            std::isfinite(colorParams.histInvSpan) &&
            colorParams.histInvSpan > 0.0f);
        if (useHist)
        {
            if (!m_impl->EnsureHistCdfUploaded(colorParams.histCdfData))
            {
                return false;
            }
            postCb.histMin = colorParams.histMin;
            postCb.histInvSpan = colorParams.histInvSpan;
            postCb.histEnabled = 1u;
            postCb.histCycles = HistogramCdf::kAutoContrastCycles;
        }

        bool subCanceled = false;
        if (!m_impl->DispatchGpuSubpixelPass(
            mode, bandConfig, refState, juliaCx, juliaCy, juliaBailout2, postCb, cancelToken, subCanceled) || subCanceled)
        {
            return false;
        }

        // Step E: Fused 4x supersampled palette coloring into the full-frame (or strip) BGRA buffer
        const UINT visGroupX = static_cast<UINT>((width + 15) / 16);
        const UINT visGroupY = static_cast<UINT>((visibleRows + 15) / 16);
        ID3D11UnorderedAccessView* resolveUavs[3]{ m_impl->movie.accumPixelsUav.Get(), nullptr, nullptr };
        m_impl->dev.context->CSSetUnorderedAccessViews(0, 3, resolveUavs, nullptr);

        ID3D11ShaderResourceView* resolveSrvs[8]{
            m_impl->buffers.outItersSrv.Get(),
            m_impl->buffers.pixelSubInfoSrv.Get(),
            m_impl->buffers.subOutSrv.Get(),
            m_impl->movie.paletteLutSrv.Get(),
            useHist ? m_impl->movie.histCdfSrv.Get() : nullptr,
            nullptr,
            nullptr,
            nullptr
        };
        m_impl->dev.context->CSSetShaderResources(0, 8, resolveSrvs);

        ID3D11ComputeShader* csResolve = m_impl->EnsureShader(GpuShaderId::PostResolve);
        if (!csResolve || !m_impl->UploadBufferDiscard(m_impl->dev.constantBuffer.Get(), &postCb, sizeof(postCb)))
        {
            m_impl->UnbindComputeResources();
            return false;
        }
        m_impl->dev.context->CSSetShader(csResolve, nullptr, 0);
        m_impl->dev.context->Dispatch(visGroupX, visGroupY, 1);

        m_impl->UnbindComputeResources();

        // For 8K+ frames exceeding single-buffer full-frame accumulation, read back only this strip;
        // otherwise flush queued GPU dispatches immediately so CPU band setup overlaps with GPU execution.
        if (!m_impl->movie.movieFullFrameAccum)
        {
            const size_t stripBytes = visiblePixels * sizeof(uint32_t);
            if (!m_impl->ReadbackBuffer(
                m_impl->movie.accumPixelsBuf.Get(), m_impl->movie.accumPixelsStaging.Get(), ioBandPixels, stripBytes))
            {
                return false;
            }
        }
        else
        {
            m_impl->dev.context->Flush();
        }

        return true;
    }

    bool GpuFractalSolver::EndMovieFrame(
        int width,
        int height,
        uint32_t* outFramePixels,
        const GpuMovieShutterParams* shutterParams)
    {
        if (!m_impl)
        {
            return false;
        }

        std::lock_guard lock(m_impl->dev.mutex);
        const bool wasFullAccum = m_impl->movie.movieFullFrameAccum;
        const bool useShutter = m_impl->movie.movieShutterBlur;
        const int expectedW = m_impl->movie.movieFrameWidth;
        const int expectedH = m_impl->movie.movieFrameHeight;
        m_impl->movie.ResetActiveFrame();

        if (!m_impl->dev.available.load(std::memory_order_acquire) || width <= 0 || height <= 0)
        {
            return false;
        }
        if (!wasFullAccum)
        {
            return true;
        }
        if (!outFramePixels)
        {
            return false;
        }

        const size_t totalPixels = static_cast<size_t>(width) * static_cast<size_t>(height);
        const size_t totalBytes = totalPixels * sizeof(uint32_t);
        if (width != expectedW || height != expectedH ||
            totalPixels > m_impl->movie.accumPixelsCapElems ||
            totalBytes > m_impl->movie.accumPixelsStagingCapBytes)
        {
            return false;
        }

        ID3D11Buffer* readbackSrc = m_impl->movie.accumPixelsBuf.Get();
        if (useShutter && shutterParams && shutterParams->tapCount > 1)
        {
            if (!m_impl->EnsureStructuredUavBuffer(
                    totalPixels, sizeof(uint32_t),
                    m_impl->movie.shutterPixelsBuf, m_impl->movie.shutterPixelsUav,
                    m_impl->movie.shutterPixelsCapElems))
            {
                return false;
            }

            ShutterCb shutterCb{};
            shutterCb.width = static_cast<uint32_t>(width);
            shutterCb.height = static_cast<uint32_t>(height);
            shutterCb.tapCount = std::min<uint32_t>(shutterParams->tapCount, kMovieShutterTapCount);
            for (uint32_t k = 0; k < shutterCb.tapCount; ++k)
            {
                shutterCb.taps[k].shiftX = shutterParams->shiftX[k];
                shutterCb.taps[k].shiftY = shutterParams->shiftY[k];
                shutterCb.taps[k].scale = shutterParams->scale[k];
            }

            if (!m_impl->UploadBufferDiscard(m_impl->dev.constantBuffer.Get(), &shutterCb, sizeof(shutterCb)))
            {
                return false;
            }

            ID3D11Buffer* cbs[]{ m_impl->dev.constantBuffer.Get() };
            m_impl->dev.context->CSSetConstantBuffers(0, 1, cbs);
            m_impl->UnbindComputeResources();

            ID3D11ComputeShader* csShutter = m_impl->EnsureShader(GpuShaderId::PostShutter);
            if (!csShutter)
            {
                return false;
            }
            ID3D11UnorderedAccessView* uavs[3]{ m_impl->movie.shutterPixelsUav.Get(), nullptr, nullptr };
            m_impl->dev.context->CSSetUnorderedAccessViews(0, 3, uavs, nullptr);
            ID3D11ShaderResourceView* srvs[8]{ m_impl->movie.accumPixelsSrv.Get() };
            m_impl->dev.context->CSSetShaderResources(0, 8, srvs);
            m_impl->dev.context->CSSetShader(csShutter, nullptr, 0);
            m_impl->dev.context->Dispatch(
                static_cast<UINT>((width + 15) / 16),
                static_cast<UINT>((height + 15) / 16),
                1);
            m_impl->UnbindComputeResources();
            readbackSrc = m_impl->movie.shutterPixelsBuf.Get();
        }

        return m_impl->ReadbackBuffer(
            readbackSrc, m_impl->movie.accumPixelsStaging.Get(), outFramePixels, totalBytes);
    }

    void GpuFractalSolver::AbortMovieFrame() noexcept
    {
        if (!m_impl)
        {
            return;
        }
        std::lock_guard lock(m_impl->dev.mutex);
        m_impl->movie.ResetActiveFrame();
    }

    bool GpuFractalSolver::TryRenderInteractiveFrame(
        const FractalConfig& config,
        const BigFloat& centerX,
        const BigFloat& centerY,
        DeepReferenceCache& referenceCache,
        const GpuMovieColorParams& colorParams,
        bool buildHistogram,
        std::vector<uint32_t>& outPixels,
        std::vector<float>* outIterations,
        const std::atomic<bool>* cancelToken,
        double& outElapsedMs)
    {
        outElapsedMs = 0.0;
        if (!m_impl || !colorParams.lutData)
        {
            return false;
        }

        const int width = config.width;
        const int height = config.height;
        const size_t totalPixels = static_cast<size_t>(width) * static_cast<size_t>(height);
        if (totalPixels == 0 || totalPixels > kMaxSingleSyncInteractivePixels)
        {
            return false;
        }

        std::lock_guard lock(m_impl->dev.mutex);
        if (!m_impl->TryRecoverDeviceLocked() || !m_impl->CanSupportConfig(config) || m_impl->movie.movieFullFrameAccum)
        {
            return false;
        }

        const auto startTime = std::chrono::high_resolution_clock::now();
        auto canceled = [&] { return cancelToken && cancelToken->load(std::memory_order_relaxed); };

        if (outPixels.size() != totalPixels)
        {
            outPixels.resize(totalPixels);
        }
        if (outIterations && outIterations->size() != totalPixels)
        {
            outIterations->resize(totalPixels);
        }

        if (config.maxIterations == 0)
        {
            std::fill(outPixels.begin(), outPixels.end(), colorParams.interiorColor);
            if (outIterations)
            {
                std::fill(outIterations->begin(), outIterations->end(), -1.0f);
            }
            outElapsedMs = std::chrono::duration<double, std::milli>(
                std::chrono::high_resolution_clock::now() - startTime).count();
            return true;
        }

        if (canceled())
        {
            return true;
        }

        if (!m_impl->EnsurePaletteLutUploaded(colorParams.lutData))
        {
            return false;
        }

        GpuShaderMode mode = GpuShaderMode::Shallow;
        DeepReferenceState refState{};
        double juliaCx = 0.0, juliaCy = 0.0, juliaBailout2 = 16.0;

        const auto prep = m_impl->PrepareModeAndCoords(
            config, centerX, centerY, referenceCache, cancelToken,
            mode, refState, juliaCx, juliaCy, juliaBailout2);
        if (prep == Impl::PrepResult::Canceled) return true;
        if (prep != Impl::PrepResult::Ok) return false;

        const bool needIterReadback = (outIterations != nullptr) || buildHistogram;
        if (!m_impl->EnsureStructuredUavSrvBuffer(
                totalPixels, sizeof(float),
                m_impl->buffers.outItersBuf, m_impl->buffers.outItersUav,
                m_impl->buffers.outItersSrv, m_impl->buffers.outItersCapElems) ||
            !m_impl->EnsureTypedUavSrvBuffer(
                totalPixels, sizeof(uint32_t), DXGI_FORMAT_R32_UINT,
                m_impl->buffers.gpuSubIdxBuf, m_impl->buffers.gpuSubIdxUav,
                m_impl->buffers.gpuSubIdxSrv, m_impl->buffers.gpuSubIdxCapElems) ||
            !m_impl->EnsureStructuredUavSrvBuffer(
                totalPixels, sizeof(GpuPixelSubInfo),
                m_impl->buffers.pixelSubInfoBuf, m_impl->buffers.pixelSubInfoUav,
                m_impl->buffers.pixelSubInfoSrv, m_impl->buffers.pixelSubInfoCapElems) ||
            !m_impl->EnsureStructuredUavSrvBuffer(
                totalPixels * 4, sizeof(float),
                m_impl->buffers.subOutBuf, m_impl->buffers.subOutUav,
                m_impl->buffers.subOutSrv, m_impl->buffers.subOutCapFloats) ||
            !m_impl->EnsureStructuredUavSrvBuffer(
                totalPixels, sizeof(uint32_t),
                m_impl->movie.accumPixelsBuf, m_impl->movie.accumPixelsUav,
                m_impl->movie.accumPixelsSrv, m_impl->movie.accumPixelsCapElems) ||
            !m_impl->EnsureStagingReadBuffer(
                totalPixels * sizeof(uint32_t), m_impl->movie.accumPixelsStaging, m_impl->movie.accumPixelsStagingCapBytes) ||
            (needIterReadback && !m_impl->EnsureStagingReadBuffer(
                totalPixels * sizeof(float), m_impl->buffers.outItersStaging, m_impl->buffers.outItersStagingCapBytes)))
        {
            return false;
        }

        ID3D11Buffer* cbs[]{ m_impl->dev.constantBuffer.Get() };
        m_impl->dev.context->CSSetConstantBuffers(0, 1, cbs);
        m_impl->UnbindComputeResources();

        // Pass 1: Primary center pixel evaluation
        bool primaryCanceled = false;
        if (!m_impl->DispatchPrimaryPass(
                mode, config, refState, juliaCx, juliaCy, juliaBailout2,
                cancelToken, primaryCanceled))
        {
            return false;
        }
        if (primaryCanceled)
        {
            return true;
        }

        PostProcessCb postCb{};
        postCb.width = static_cast<uint32_t>(width);
        postCb.bandHeight = static_cast<uint32_t>(height);
        postCb.visibleRows = static_cast<uint32_t>(height);
        postCb.topHalo = 0u;
        postCb.destRowOffset = 0u;
        postCb.fractalType = static_cast<uint32_t>(config.fractalType);
        postCb.smoothFlag = config.smooth ? 1u : 0u;
        postCb.invertFlag = colorParams.invert ? 1u : 0u;
        postCb.frequency = colorParams.frequency;
        postCb.phaseOffset = colorParams.phaseOffset;
        postCb.interiorColor = colorParams.interiorColor;
        postCb.avgRgb = colorParams.avgRgb;
        postCb.subGroupThreads =
            (mode == GpuShaderMode::PerturbLds || mode == GpuShaderMode::PerturbLdsBla) ? 512u : 256u;
        postCb.keyframeOversampled = colorParams.keyframeOversampled ? 1u : 0u;
        postCb.lightDirX = colorParams.lightDirX;
        postCb.lightDirY = colorParams.lightDirY;
        postCb.lightDirZ = colorParams.lightDirZ;
        postCb.lightStrength = (std::isfinite(colorParams.lightStrength) && colorParams.lightStrength > 0.0f)
            ? std::clamp(colorParams.lightStrength, 0.0f, DirectionalLightingParams::MaxStrength)
            : 0.0f;
        postCb.filterPaletteFlag = 1u;

        // Optional histogram CDF build (only reads back iterations early when auto-contrast is enabled)
        bool iterationsReadBack = false;
        bool useHist = false;
        if (buildHistogram)
        {
            std::vector<float> tempIters;
            std::vector<float>& iterTarget = outIterations ? *outIterations : tempIters;
            if (iterTarget.size() != totalPixels)
            {
                iterTarget.resize(totalPixels);
            }
            if (!m_impl->ReadbackBuffer(
                    m_impl->buffers.outItersBuf.Get(),
                    m_impl->buffers.outItersStaging.Get(),
                    iterTarget.data(),
                    totalPixels * sizeof(float)))
            {
                return false;
            }
            iterationsReadBack = true;
            if (canceled()) return true;

            const HistogramCdf hist = ColorTheme::BuildHistogramCdf(iterTarget, totalPixels, config.fractalType);
            if (hist.valid && std::isfinite(hist.minVal) && std::isfinite(hist.invSpan) && hist.invSpan > 0.0f)
            {
                if (!m_impl->EnsureHistCdfUploaded(hist.cdf.data()))
                {
                    return false;
                }
                postCb.histMin = hist.minVal;
                postCb.histInvSpan = hist.invSpan;
                postCb.histEnabled = 1u;
                postCb.histCycles = HistogramCdf::kAutoContrastCycles;
                useHist = true;
            }
        }
        else if (colorParams.histCdfData != nullptr &&
                 std::isfinite(colorParams.histMin) &&
                 std::isfinite(colorParams.histInvSpan) &&
                 colorParams.histInvSpan > 0.0f)
        {
            if (!m_impl->EnsureHistCdfUploaded(colorParams.histCdfData))
            {
                return false;
            }
            postCb.histMin = colorParams.histMin;
            postCb.histInvSpan = colorParams.histInvSpan;
            postCb.histEnabled = 1u;
            postCb.histCycles = HistogramCdf::kAutoContrastCycles;
            useHist = true;
        }

        // Pass 2: GPU 3x3 boundary detection + DispatchIndirect 4x subpixels
        bool subCanceled = false;
        if (!m_impl->DispatchGpuSubpixelPass(
                mode, config, refState, juliaCx, juliaCy, juliaBailout2, postCb, cancelToken, subCanceled))
        {
            return false;
        }
        if (subCanceled)
        {
            return true;
        }

        // Pass 3: Fused GPU supersampled palette coloring + lighting + histogram resolve
        ID3D11ComputeShader* csResolve = m_impl->EnsureShader(GpuShaderId::PostResolve);
        if (!csResolve || !m_impl->UploadBufferDiscard(m_impl->dev.constantBuffer.Get(), &postCb, sizeof(postCb)))
        {
            m_impl->UnbindComputeResources();
            return false;
        }

        ID3D11UnorderedAccessView* resolveUavs[3]{ m_impl->movie.accumPixelsUav.Get(), nullptr, nullptr };
        m_impl->dev.context->CSSetUnorderedAccessViews(0, 3, resolveUavs, nullptr);
        ID3D11ShaderResourceView* resolveSrvs[8]{
            m_impl->buffers.outItersSrv.Get(),
            m_impl->buffers.pixelSubInfoSrv.Get(),
            m_impl->buffers.subOutSrv.Get(),
            m_impl->movie.paletteLutSrv.Get(),
            useHist ? m_impl->movie.histCdfSrv.Get() : nullptr,
            nullptr,
            nullptr,
            nullptr
        };
        m_impl->dev.context->CSSetShaderResources(0, 8, resolveSrvs);
        m_impl->dev.context->CSSetShader(csResolve, nullptr, 0);
        m_impl->dev.context->Dispatch(
            static_cast<UINT>((width + 15) / 16),
            static_cast<UINT>((height + 15) / 16),
            1);
        m_impl->UnbindComputeResources();

        if (canceled())
        {
            return true;
        }

        // Queue both staging copies before mapping so there is only one GPU wait.
        const size_t pixelBytes = totalPixels * sizeof(uint32_t);
        D3D11_BOX pixBox{ 0, 0, 0, static_cast<UINT>(pixelBytes), 1, 1 };
        m_impl->dev.context->CopySubresourceRegion(
            m_impl->movie.accumPixelsStaging.Get(), 0, 0, 0, 0, m_impl->movie.accumPixelsBuf.Get(), 0, &pixBox);

        const bool copyItersNow = (outIterations != nullptr) && !iterationsReadBack;
        const size_t iterBytes = totalPixels * sizeof(float);
        if (copyItersNow)
        {
            D3D11_BOX iterBox{ 0, 0, 0, static_cast<UINT>(iterBytes), 1, 1 };
            m_impl->dev.context->CopySubresourceRegion(
                m_impl->buffers.outItersStaging.Get(), 0, 0, 0, 0, m_impl->buffers.outItersBuf.Get(), 0, &iterBox);
        }

        D3D11_MAPPED_SUBRESOURCE mappedPixels{};
        if (FAILED(m_impl->dev.context->Map(m_impl->movie.accumPixelsStaging.Get(), 0, D3D11_MAP_READ, 0, &mappedPixels)))
        {
            m_impl->CheckDeviceLost();
            return false;
        }
        std::memcpy(outPixels.data(), mappedPixels.pData, pixelBytes);
        m_impl->dev.context->Unmap(m_impl->movie.accumPixelsStaging.Get(), 0);

        if (copyItersNow)
        {
            D3D11_MAPPED_SUBRESOURCE mappedIters{};
            if (FAILED(m_impl->dev.context->Map(m_impl->buffers.outItersStaging.Get(), 0, D3D11_MAP_READ, 0, &mappedIters)))
            {
                m_impl->CheckDeviceLost();
                return false;
            }
            std::memcpy(outIterations->data(), mappedIters.pData, iterBytes);
            m_impl->dev.context->Unmap(m_impl->buffers.outItersStaging.Get(), 0);
        }

        outElapsedMs = std::chrono::duration<double, std::milli>(
            std::chrono::high_resolution_clock::now() - startTime).count();
        return true;
    }
}
