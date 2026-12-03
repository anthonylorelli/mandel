#include "GpuFractalSolverImpl.h"
#include "RenderPass.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <omp.h>
#include <stdexcept>
#include <vector>

namespace Mandelbrot
{
    using namespace detail;

    GpuFractalSolver::GpuFractalSolver(bool allowSoftwareAdapter)
        : m_impl(std::make_unique<Impl>(allowSoftwareAdapter))
    {
    }

    GpuFractalSolver::~GpuFractalSolver() = default;

    bool GpuFractalSolver::IsAvailable() const noexcept
    {
        return m_impl && m_impl->EnsureAvailableWithRecovery();
    }

    bool GpuFractalSolver::IsUsingSoftwareAdapter() const noexcept
    {
        return m_impl && m_impl->dev.usingSoftwareAdapter.load(std::memory_order_acquire);
    }

    bool GpuFractalSolver::CanSupportConfig(const FractalConfig& config) const noexcept
    {
        return m_impl && m_impl->EnsureAvailableWithRecovery() && m_impl->CanSupportConfig(config);
    }

    void GpuFractalSolver::SetMultiPassSubpixelsEnabled(bool enabled) noexcept
    {
        if (!m_impl) return;
        std::lock_guard lock(m_impl->dev.mutex);
        m_impl->movie.multiPassSubpixelsEnabled = enabled;
    }

    void GpuFractalSolver::SetMultiPassSubpixelBatchLimit(size_t maxRays) noexcept
    {
        if (!m_impl) return;
        std::lock_guard lock(m_impl->dev.mutex);
        m_impl->movie.multiPassSubpixelBatchLimit = (maxRays == 0)
            ? kMaxMultiPassSubRays
            : std::clamp<size_t>(maxRays, 1, kMaxMultiPassSubRays);
    }

    void GpuFractalSolver::SetFullFrameAccumMaxPixels(size_t maxPixels) noexcept
    {
        if (!m_impl) return;
        std::lock_guard lock(m_impl->dev.mutex);
        m_impl->movie.fullFrameAccumMaxPixels = (maxPixels == 0)
            ? kMaxFullFrameAccumPixels
            : std::min<size_t>(maxPixels, kMaxFullFrameAccumPixels);
    }

    bool GpuFractalSolver::LastMovieFrameUsedFullAccum() const noexcept
    {
        if (!m_impl) return false;
        std::lock_guard lock(m_impl->dev.mutex);
        return m_impl->movie.lastMovieFrameUsedFullAccum;
    }

    bool GpuFractalSolver::Impl::DispatchPrimaryPass(
        GpuShaderMode mode,
        const FractalConfig& config,
        const DeepReferenceState& refState,
        double juliaCx,
        double juliaCy,
        double juliaBailout2,
        const std::atomic<bool>* cancelToken,
        bool& outCanceled,
        const GpuSkipRect* primSkipRect)
    {
        outCanceled = false;
        auto canceled = [&] { return cancelToken && cancelToken->load(std::memory_order_relaxed); };
        const int width = config.width;
        const int height = config.height;
        const size_t totalPixels = static_cast<size_t>(width) * static_cast<size_t>(height);
        const UINT zeros[4]{ 0, 0, 0, 0 };
        const UINT primGroupX = (mode == GpuShaderMode::PerturbLds || mode == GpuShaderMode::PerturbLdsBla)
            ? static_cast<UINT>((width + 31) / 32)
            : static_cast<UINT>((width + 15) / 16);

        const uint32_t maxIterU = static_cast<uint32_t>(config.maxIterations);
        ID3D11ComputeShader* csStage0 = nullptr;
        ID3D11ComputeShader* csActiveInd = nullptr;
        ID3D11ComputeShader* csResume = nullptr;
        const bool useMultiPass =
            (mode == GpuShaderMode::PerturbLdsBla || mode == GpuShaderMode::PerturbDeepExp) &&
            maxIterU > kMultiPassMinMaxIter &&
            EnsureStructuredUavBuffer(
                totalPixels, sizeof(GpuPerturbState),
                buffers.activeStateBuf, buffers.activeStateUav, buffers.activeStateCapElems) &&
            EnsureStructuredUavBuffer(
                totalPixels, sizeof(GpuPerturbCycleState),
                buffers.activeCycleBuf, buffers.activeCycleUav, buffers.activeCycleCapElems) &&
            EnsureTypedUavSrvBuffer(
                totalPixels, sizeof(uint32_t), DXGI_FORMAT_R32_UINT,
                buffers.activeIdxBuf[0], buffers.activeIdxUav[0], buffers.activeIdxSrv[0], buffers.activeIdxCapElems[0]) &&
            EnsureTypedUavSrvBuffer(
                totalPixels, sizeof(uint32_t), DXGI_FORMAT_R32_UINT,
                buffers.activeIdxBuf[1], buffers.activeIdxUav[1], buffers.activeIdxSrv[1], buffers.activeIdxCapElems[1]) &&
            (csStage0 = EnsureShader(
                (mode == GpuShaderMode::PerturbLdsBla) ? GpuShaderId::LdsBlaStage0 : GpuShaderId::DeepExpStage0)) != nullptr &&
            (csActiveInd = EnsureShader(GpuShaderId::PostBuildActiveIndirect)) != nullptr &&
            (csResume = EnsureShader(
                (mode == GpuShaderMode::PerturbLdsBla) ? GpuShaderId::LdsBlaResume : GpuShaderId::DeepExpResume)) != nullptr;

        if (useMultiPass)
        {
            const uint32_t stage0Limit = std::min<uint32_t>(1024u, maxIterU);
            dev.context->ClearUnorderedAccessViewUint(buffers.activeCountUav[0].Get(), zeros);

            BindFractalSrvs(mode, nullptr, nullptr);
            ID3D11UnorderedAccessView* stage0Uavs[6]{
                buffers.outItersUav.Get(),
                nullptr,
                buffers.activeStateUav.Get(),
                buffers.activeIdxUav[0].Get(),
                buffers.activeCountUav[0].Get(),
                buffers.activeCycleUav.Get()
            };
            dev.context->CSSetUnorderedAccessViews(0, 6, stage0Uavs, nullptr);
            dev.context->CSSetShader(csStage0, nullptr, 0);

            if (!UploadFractalCb(
                mode, config, refState, juliaCx, juliaCy, juliaBailout2,
                0u, 0u, 0u, stage0Limit, 0u, 0u, primSkipRect))
            {
                UnbindComputeResources();
                return false;
            }
            dev.context->Dispatch(primGroupX, static_cast<UINT>((height + 15) / 16), 1);

            if (!DispatchMultiPassResumeLoop(
                mode, config, refState, juliaCx, juliaCy, juliaBailout2,
                csActiveInd, csResume, stage0Limit, false, 0u, true, cancelToken, outCanceled))
            {
                return false;
            }
            UnbindComputeResources();
            return true;
        }

        BindFractalSrvs(mode, nullptr, nullptr);
        ID3D11UnorderedAccessView* primUavs[3]{ buffers.outItersUav.Get(), nullptr, nullptr };
        dev.context->CSSetUnorderedAccessViews(0, 3, primUavs, nullptr);
        if (!SetPrimaryShader(mode))
        {
            UnbindComputeResources();
            return false;
        }

        const size_t maxRowsByTdr = std::max<size_t>(
            1,
            static_cast<size_t>(kMaxPrimaryIterBudget /
                (static_cast<uint64_t>(width) * static_cast<uint64_t>(std::max(1, config.maxIterations)))));
        size_t chunkRowsCap = std::min<size_t>(static_cast<size_t>(height), maxRowsByTdr);
        if (chunkRowsCap < static_cast<size_t>(height) && chunkRowsCap >= 16)
        {
            chunkRowsCap &= ~static_cast<size_t>(15);
        }
        const int maxChunkRows = static_cast<int>(chunkRowsCap);

        for (int rowStart = 0; rowStart < height; rowStart += maxChunkRows)
        {
            if (canceled())
            {
                UnbindComputeResources();
                outCanceled = true;
                return true;
            }
            const int chunkRows = std::min(maxChunkRows, height - rowStart);
            if (!UploadFractalCb(
                mode, config, refState, juliaCx, juliaCy, juliaBailout2,
                static_cast<uint32_t>(rowStart), static_cast<uint32_t>(rowStart), 0u, 0u,
                static_cast<uint32_t>(rowStart + chunkRows), 0u, primSkipRect))
            {
                UnbindComputeResources();
                return false;
            }
            dev.context->Dispatch(primGroupX, static_cast<UINT>((chunkRows + 15) / 16), 1);
        }
        UnbindComputeResources();
        return true;
    }

    bool GpuFractalSolver::Impl::TryComputeSingleSyncInteractive(
        GpuShaderMode mode,
        const FractalConfig& config,
        const DeepReferenceState& refState,
        double juliaCx,
        double juliaCy,
        double juliaBailout2,
        std::vector<float>& outIterations,
        const std::atomic<bool>* cancelToken,
        std::vector<SubpixelSamples>* subpixelSamples,
        bool& outCanceled)
    {
        outCanceled = false;
        auto canceled = [&] { return cancelToken && cancelToken->load(std::memory_order_relaxed); };
        const int width = config.width;
        const int height = config.height;
        const size_t totalPixels = static_cast<size_t>(width) * static_cast<size_t>(height);

        if (!EnsureStructuredUavSrvBuffer(
                totalPixels, sizeof(float),
                buffers.outItersBuf, buffers.outItersUav, buffers.outItersSrv, buffers.outItersCapElems) ||
            !EnsureStagingReadBuffer(
                totalPixels * sizeof(float), buffers.outItersStaging, buffers.outItersStagingCapBytes))
        {
            return false;
        }

        if (subpixelSamples)
        {
            if (!EnsureTypedUavSrvBuffer(
                    totalPixels, sizeof(uint32_t), DXGI_FORMAT_R32_UINT,
                    buffers.gpuSubIdxBuf, buffers.gpuSubIdxUav, buffers.gpuSubIdxSrv, buffers.gpuSubIdxCapElems) ||
                !EnsureStructuredUavSrvBuffer(
                    totalPixels, sizeof(GpuPixelSubInfo),
                    buffers.pixelSubInfoBuf, buffers.pixelSubInfoUav, buffers.pixelSubInfoSrv, buffers.pixelSubInfoCapElems) ||
                !EnsureStructuredUavSrvBuffer(
                    totalPixels * 4, sizeof(float),
                    buffers.subOutBuf, buffers.subOutUav, buffers.subOutSrv, buffers.subOutCapFloats) ||
                !EnsureStagingReadBuffer(
                    sizeof(uint32_t), buffers.subCounterStaging, buffers.subCounterStagingCapBytes))
            {
                return false;
            }
        }

        ID3D11Buffer* cbs[]{ dev.constantBuffer.Get() };
        dev.context->CSSetConstantBuffers(0, 1, cbs);
        UnbindComputeResources();

        // Pass 1: Primary evaluation (multi-pass active-pixel compaction when maxIter > 2048)
        bool primaryCanceled = false;
        if (!DispatchPrimaryPass(
                mode, config, refState, juliaCx, juliaCy, juliaBailout2,
                cancelToken, primaryCanceled))
        {
            return false;
        }
        if (primaryCanceled)
        {
            outCanceled = true;
            return true;
        }

        // Pass 2: GPU-driven 3x3 boundary detection + 16x16 spatial compaction + DispatchIndirect 4x subpixels
        bool ranSubpixelPass = false;
        if (subpixelSamples && !canceled())
        {
            PostProcessCb postCb{};
            postCb.width = static_cast<uint32_t>(width);
            postCb.bandHeight = static_cast<uint32_t>(height);
            postCb.visibleRows = static_cast<uint32_t>(height);
            postCb.topHalo = 0u;
            postCb.destRowOffset = 0u;
            postCb.fractalType = static_cast<uint32_t>(config.fractalType);
            postCb.smoothFlag = config.smooth ? 1u : 0u;
            postCb.subGroupThreads =
                (mode == GpuShaderMode::PerturbLds || mode == GpuShaderMode::PerturbLdsBla) ? 512u : 256u;

            bool subCanceled = false;
            if (!DispatchGpuSubpixelPass(
                mode, config, refState, juliaCx, juliaCy, juliaBailout2, postCb, cancelToken, subCanceled))
            {
                return false;
            }
            if (subCanceled)
            {
                subpixelSamples->clear();
                outCanceled = true;
                return true;
            }

            // Queue counter copy alongside primary iteration copy so there is only one GPU wait
            D3D11_BOX countBox{ 0, 0, 0, sizeof(uint32_t), 1, 1 };
            dev.context->CopySubresourceRegion(
                buffers.subCounterStaging.Get(), 0, 0, 0, 0, buffers.subCounterBuf.Get(), 0, &countBox);
            ranSubpixelPass = true;
        }

        if (canceled())
        {
            if (subpixelSamples) subpixelSamples->clear();
            outCanceled = true;
            return true;
        }

        // Read back primary iteration buffer (single frame sync point)
        if (!ReadbackBuffer(
            buffers.outItersBuf.Get(),
            buffers.outItersStaging.Get(),
            outIterations.data(),
            totalPixels * sizeof(float)))
        {
            return false;
        }

        if (ranSubpixelPass && !canceled())
        {
            D3D11_MAPPED_SUBRESOURCE mappedCount{};
            if (FAILED(dev.context->Map(buffers.subCounterStaging.Get(), 0, D3D11_MAP_READ, 0, &mappedCount)))
            {
                CheckDeviceLost();
                subpixelSamples->clear();
                return false;
            }
            const uint32_t rawSubCount = *static_cast<const uint32_t*>(mappedCount.pData);
            dev.context->Unmap(buffers.subCounterStaging.Get(), 0);

            const size_t subCount = std::min<size_t>(rawSubCount, totalPixels);
            if (subCount > 0)
            {
                const size_t infoBytes = totalPixels * sizeof(GpuPixelSubInfo);
                const size_t subBytes = subCount * 4 * sizeof(float);
                if (!EnsureStagingReadBuffer(
                        infoBytes, buffers.pixelSubInfoStaging, buffers.pixelSubInfoStagingCapBytes) ||
                    !EnsureStagingReadBuffer(
                        subBytes, buffers.subOutStaging, buffers.subOutStagingCapBytes))
                {
                    subpixelSamples->clear();
                    return false;
                }

                D3D11_BOX infoBox{ 0, 0, 0, static_cast<UINT>(infoBytes), 1, 1 };
                dev.context->CopySubresourceRegion(
                    buffers.pixelSubInfoStaging.Get(), 0, 0, 0, 0, buffers.pixelSubInfoBuf.Get(), 0, &infoBox);
                D3D11_BOX subBox{ 0, 0, 0, static_cast<UINT>(subBytes), 1, 1 };
                dev.context->CopySubresourceRegion(
                    buffers.subOutStaging.Get(), 0, 0, 0, 0, buffers.subOutBuf.Get(), 0, &subBox);

                D3D11_MAPPED_SUBRESOURCE mappedInfo{};
                if (FAILED(dev.context->Map(buffers.pixelSubInfoStaging.Get(), 0, D3D11_MAP_READ, 0, &mappedInfo)))
                {
                    CheckDeviceLost();
                    subpixelSamples->clear();
                    return false;
                }
                D3D11_MAPPED_SUBRESOURCE mappedSub{};
                if (FAILED(dev.context->Map(buffers.subOutStaging.Get(), 0, D3D11_MAP_READ, 0, &mappedSub)))
                {
                    dev.context->Unmap(buffers.pixelSubInfoStaging.Get(), 0);
                    CheckDeviceLost();
                    subpixelSamples->clear();
                    return false;
                }

                const auto* infoPtr = static_cast<const GpuPixelSubInfo*>(mappedInfo.pData);
                const auto* subPtr = static_cast<const float*>(mappedSub.pData);

                // Emit SubpixelSamples in strictly ascending pixelIndex order for ColorTheme::Recolor.
                std::vector<size_t> rowOffsets(static_cast<size_t>(height) + 1, 0);
                #pragma omp parallel for schedule(static)
                for (int y = 0; y < height; ++y)
                {
                    const GpuPixelSubInfo* row = infoPtr + static_cast<size_t>(y) * static_cast<size_t>(width);
                    size_t cnt = 0;
                    for (int x = 0; x < width; ++x)
                    {
                        if (row[x].weight > 0.0f && row[x].slot < subCount) ++cnt;
                    }
                    rowOffsets[static_cast<size_t>(y) + 1] = cnt;
                }
                for (int y = 0; y < height; ++y)
                {
                    rowOffsets[static_cast<size_t>(y) + 1] += rowOffsets[static_cast<size_t>(y)];
                }

                subpixelSamples->resize(rowOffsets.back());
                #pragma omp parallel for schedule(static)
                for (int y = 0; y < height; ++y)
                {
                    size_t dstIdx = rowOffsets[static_cast<size_t>(y)];
                    if (dstIdx == rowOffsets[static_cast<size_t>(y) + 1]) continue;
                    const size_t rowBase = static_cast<size_t>(y) * static_cast<size_t>(width);
                    for (int x = 0; x < width; ++x)
                    {
                        const size_t pixIdx = rowBase + static_cast<size_t>(x);
                        const GpuPixelSubInfo info = infoPtr[pixIdx];
                        if (info.weight <= 0.0f || info.slot >= subCount) continue;
                        auto& dst = (*subpixelSamples)[dstIdx++];
                        dst.pixelIndex = static_cast<uint32_t>(pixIdx);
                        dst.weight = info.weight;
                        const float* s4 = subPtr + static_cast<size_t>(info.slot) * 4;
                        dst.iterations[0] = s4[0];
                        dst.iterations[1] = s4[1];
                        dst.iterations[2] = s4[2];
                        dst.iterations[3] = s4[3];
                    }
                }

                dev.context->Unmap(buffers.subOutStaging.Get(), 0);
                dev.context->Unmap(buffers.pixelSubInfoStaging.Get(), 0);
            }
        }

        if (canceled() && subpixelSamples)
        {
            subpixelSamples->clear();
        }
        return true;
    }

    bool GpuFractalSolver::Impl::TryComputeChunkedLargeFrame(
        GpuShaderMode mode,
        const FractalConfig& config,
        const DeepReferenceState& refState,
        double juliaCx,
        double juliaCy,
        double juliaBailout2,
        std::vector<float>& sampleWeights,
        std::vector<float>& outIterations,
        const std::atomic<bool>* cancelToken,
        std::vector<SubpixelSamples>* subpixelSamples,
        bool& outCanceled)
    {
        outCanceled = false;
        auto canceled = [&] { return cancelToken && cancelToken->load(std::memory_order_relaxed); };
        const int width = config.width;
        const int height = config.height;
        const int maxIter = config.maxIterations;

        const size_t maxRowsByMem = std::max<size_t>(1, kMaxPrimaryChunkPixels / static_cast<size_t>(width));
        const size_t maxRowsByTdr = std::max<size_t>(
            1,
            static_cast<size_t>(kMaxPrimaryIterBudget /
                (static_cast<uint64_t>(width) * static_cast<uint64_t>(std::max(1, maxIter)))));
        size_t chunkRowsCap = std::min<size_t>({ static_cast<size_t>(height), maxRowsByMem, maxRowsByTdr });
        if (chunkRowsCap < static_cast<size_t>(height) && chunkRowsCap >= 16)
        {
            chunkRowsCap &= ~static_cast<size_t>(15);
        }
        const int maxChunkRows = static_cast<int>(chunkRowsCap);
        const size_t primaryChunkCap = static_cast<size_t>(width) * static_cast<size_t>(maxChunkRows);

        if (!EnsureStructuredUavSrvBuffer(
                primaryChunkCap, sizeof(float),
                buffers.outItersBuf, buffers.outItersUav, buffers.outItersSrv, buffers.outItersCapElems) ||
            !EnsureStagingReadBuffer(
                primaryChunkCap * sizeof(float), buffers.outItersStaging, buffers.outItersStagingCapBytes))
        {
            return false;
        }

        ID3D11Buffer* cbs[]{ dev.constantBuffer.Get() };
        dev.context->CSSetConstantBuffers(0, 1, cbs);
        UnbindComputeResources();

        // Pass 1: Primary center pixel evaluation (chunked by rows for TDR safety and bounded VRAM)
        BindFractalSrvs(mode, nullptr, nullptr);
        ID3D11UnorderedAccessView* primUavs[3]{ buffers.outItersUav.Get(), nullptr, nullptr };
        dev.context->CSSetUnorderedAccessViews(0, 3, primUavs, nullptr);
        if (!SetPrimaryShader(mode))
        {
            UnbindComputeResources();
            return false;
        }

        const UINT groupX = (mode == GpuShaderMode::PerturbLds || mode == GpuShaderMode::PerturbLdsBla)
            ? static_cast<UINT>((width + 31) / 32)
            : static_cast<UINT>((width + 15) / 16);

        for (int rowStart = 0; rowStart < height; rowStart += maxChunkRows)
        {
            if (canceled())
            {
                UnbindComputeResources();
                outCanceled = true;
                return true;
            }
            const int chunkRows = std::min(maxChunkRows, height - rowStart);
            const size_t chunkFloats = static_cast<size_t>(width) * static_cast<size_t>(chunkRows);

            if (!UploadFractalCb(
                mode, config, refState, juliaCx, juliaCy, juliaBailout2,
                static_cast<uint32_t>(rowStart), 0u, 0u, 0u,
                static_cast<uint32_t>(rowStart + chunkRows)))
            {
                UnbindComputeResources();
                return false;
            }

            const UINT groupY = static_cast<UINT>((chunkRows + 15) / 16);
            dev.context->Dispatch(groupX, groupY, 1);

            if (!ReadbackBuffer(
                buffers.outItersBuf.Get(),
                buffers.outItersStaging.Get(),
                outIterations.data() + static_cast<size_t>(rowStart) * static_cast<size_t>(width),
                chunkFloats * sizeof(float)))
            {
                UnbindComputeResources();
                return false;
            }
        }

        // Pass 2: Optional 4x adaptive boundary subpixel refinement
        if (subpixelSamples && !canceled())
        {
            if (!BuildSubpixelMask(
                width, height, config.smooth, config.fractalType,
                outIterations, sampleWeights, *subpixelSamples, cancelToken, &buffers.hostSlotOfPixel))
            {
                subpixelSamples->clear();
                UnbindComputeResources();
                outCanceled = true;
                return true;
            }
            const size_t subCount = subpixelSamples->size();

            if (subCount > 0)
            {
                // Group active pixels into 16x16 spatial tiles for wave coherence while preserving sorted output slots
                const int tilesX = (width + 15) / 16;
                const int tilesY = (height + 15) / 16;
                const int numTiles = tilesX * tilesY;
                std::vector<size_t> tileOffsets(static_cast<size_t>(numTiles) + 1, 0);

                #pragma omp parallel for schedule(static)
                for (int ty = 0; ty < tilesY; ++ty)
                {
                    const int y0 = ty * 16, y1 = std::min(height, y0 + 16);
                    for (int tx = 0; tx < tilesX; ++tx)
                    {
                        const int x0 = tx * 16, x1 = std::min(width, x0 + 16);
                        size_t cnt = 0;
                        for (int y = y0; y < y1; ++y)
                        {
                            const float* wRow = sampleWeights.data() + static_cast<size_t>(y) * static_cast<size_t>(width);
                            for (int x = x0; x < x1; ++x)
                            {
                                if (wRow[x] > 0.0f) ++cnt;
                            }
                        }
                        tileOffsets[static_cast<size_t>(ty * tilesX + tx) + 1] = cnt;
                    }
                }
                for (int t = 0; t < numTiles; ++t)
                {
                    tileOffsets[static_cast<size_t>(t) + 1] += tileOffsets[static_cast<size_t>(t)];
                }

                buffers.hostTiledPixels.resize(subCount);
                buffers.hostTiledSlots.resize(subCount);

                #pragma omp parallel for schedule(static)
                for (int ty = 0; ty < tilesY; ++ty)
                {
                    const int y0 = ty * 16, y1 = std::min(height, y0 + 16);
                    for (int tx = 0; tx < tilesX; ++tx)
                    {
                        const size_t t = static_cast<size_t>(ty * tilesX + tx);
                        size_t wp = tileOffsets[t];
                        if (wp == tileOffsets[t + 1]) continue;
                        const int x0 = tx * 16, x1 = std::min(width, x0 + 16);
                        for (int y = y0; y < y1; ++y)
                        {
                            for (int x = x0; x < x1; ++x)
                            {
                                const size_t idx = static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x);
                                if (sampleWeights[idx] <= 0.0f) continue;
                                buffers.hostTiledPixels[wp] = static_cast<uint32_t>(idx);
                                buffers.hostTiledSlots[wp] = buffers.hostSlotOfPixel[idx];
                                ++wp;
                            }
                        }
                    }
                }

                const size_t maxBatchPix = std::min(subCount, kMaxSubpixelBatchPixels);
                if (!EnsureTypedSrvBuffer(
                        maxBatchPix, 4, DXGI_FORMAT_R32_UINT,
                        buffers.subIdxBuf, buffers.subIdxSrv, buffers.subIdxCapElems) ||
                    !EnsureStructuredUavSrvBuffer(
                        maxBatchPix * 4, sizeof(float),
                        buffers.subOutBuf, buffers.subOutUav, buffers.subOutSrv, buffers.subOutCapFloats) ||
                    !EnsureStagingReadBuffer(
                        maxBatchPix * 4 * sizeof(float), buffers.subOutStaging, buffers.subOutStagingCapBytes))
                {
                    subpixelSamples->clear();
                    UnbindComputeResources();
                    return false;
                }

                ID3D11UnorderedAccessView* subUavs[3]{ nullptr, buffers.subOutUav.Get(), nullptr };
                dev.context->CSSetUnorderedAccessViews(0, 3, subUavs, nullptr);
                BindFractalSrvs(mode, buffers.subIdxSrv.Get(), nullptr);
                if (!SetSubpixelShader(mode))
                {
                    subpixelSamples->clear();
                    UnbindComputeResources();
                    return false;
                }

                const uint32_t subGroupThreads =
                    (mode == GpuShaderMode::PerturbLds || mode == GpuShaderMode::PerturbLdsBla) ? 512u : 256u;

                for (size_t batchStart = 0; batchStart < subCount; batchStart += kMaxSubpixelBatchPixels)
                {
                    if (canceled())
                    {
                        subpixelSamples->clear();
                        UnbindComputeResources();
                        outCanceled = true;
                        return true;
                    }
                    const size_t batchPix = std::min(kMaxSubpixelBatchPixels, subCount - batchStart);
                    const uint32_t subTotal = static_cast<uint32_t>(batchPix * 4);

                    if (!UploadBufferDiscard(
                            buffers.subIdxBuf.Get(),
                            buffers.hostTiledPixels.data() + batchStart,
                            batchPix * sizeof(uint32_t)) ||
                        !UploadFractalCb(
                            mode, config, refState, juliaCx, juliaCy, juliaBailout2,
                            0u, 0u, subTotal))
                    {
                        subpixelSamples->clear();
                        UnbindComputeResources();
                        return false;
                    }

                    const UINT groups = static_cast<UINT>((subTotal + subGroupThreads - 1u) / subGroupThreads);
                    dev.context->Dispatch(groups, 1, 1);

                    buffers.hostSubFloats.resize(subTotal);
                    if (!ReadbackBuffer(
                        buffers.subOutBuf.Get(),
                        buffers.subOutStaging.Get(),
                        buffers.hostSubFloats.data(),
                        subTotal * sizeof(float)))
                    {
                        subpixelSamples->clear();
                        UnbindComputeResources();
                        return false;
                    }

                    #pragma omp parallel for schedule(static)
                    for (intptr_t i = 0; i < static_cast<intptr_t>(batchPix); ++i)
                    {
                        const uint32_t slot = buffers.hostTiledSlots[batchStart + static_cast<size_t>(i)];
                        auto& dst = (*subpixelSamples)[slot];
                        dst.iterations[0] = buffers.hostSubFloats[static_cast<size_t>(i) * 4 + 0];
                        dst.iterations[1] = buffers.hostSubFloats[static_cast<size_t>(i) * 4 + 1];
                        dst.iterations[2] = buffers.hostSubFloats[static_cast<size_t>(i) * 4 + 2];
                        dst.iterations[3] = buffers.hostSubFloats[static_cast<size_t>(i) * 4 + 3];
                    }
                }

                if (canceled())
                {
                    subpixelSamples->clear();
                    UnbindComputeResources();
                    outCanceled = true;
                    return true;
                }
            }
        }

        UnbindComputeResources();
        return true;
    }

    bool GpuFractalSolver::TryCompute(
        const FractalConfig& config,
        const BigFloat& centerX,
        const BigFloat& centerY,
        DeepReferenceCache& referenceCache,
        std::vector<float>& sampleWeights,
        std::vector<float>& outIterations,
        const std::atomic<bool>* cancelToken,
        std::vector<SubpixelSamples>* subpixelSamples,
        double& outElapsedMs)
    {
        outElapsedMs = 0.0;
        if (!m_impl)
        {
            return false;
        }

        std::lock_guard lock(m_impl->dev.mutex);
        if (!m_impl->TryRecoverDeviceLocked() || !m_impl->CanSupportConfig(config))
        {
            return false;
        }
        const auto startTime = std::chrono::high_resolution_clock::now();
        auto canceled = [&] { return cancelToken && cancelToken->load(std::memory_order_relaxed); };

        if (subpixelSamples) subpixelSamples->clear();
        const size_t totalPixels = static_cast<size_t>(config.width) * static_cast<size_t>(config.height);

        if (subpixelSamples && totalPixels > std::numeric_limits<uint32_t>::max())
        {
            throw std::length_error("Supersampling image is too large.");
        }

        if (outIterations.size() != totalPixels)
        {
            outIterations.resize(totalPixels);
        }

        if (config.maxIterations == 0)
        {
            std::fill(outIterations.begin(), outIterations.end(), -1.0f);
            outElapsedMs = std::chrono::duration<double, std::milli>(
                std::chrono::high_resolution_clock::now() - startTime).count();
            return true;
        }

        if (canceled())
        {
            return true;
        }

        GpuShaderMode mode = GpuShaderMode::Shallow;
        DeepReferenceState refState{};
        double juliaCx = 0.0, juliaCy = 0.0, juliaBailout2 = 16.0;

        const auto prep = m_impl->PrepareModeAndCoords(
            config, centerX, centerY, referenceCache, cancelToken,
            mode, refState, juliaCx, juliaCy, juliaBailout2);
        if (prep == Impl::PrepResult::Canceled) return true;
        if (prep != Impl::PrepResult::Ok) return false;

        bool wasCanceled = false;
        const bool ok = (totalPixels <= kMaxSingleSyncInteractivePixels)
            ? m_impl->TryComputeSingleSyncInteractive(
                  mode, config, refState, juliaCx, juliaCy, juliaBailout2,
                  outIterations, cancelToken, subpixelSamples, wasCanceled)
            : m_impl->TryComputeChunkedLargeFrame(
                  mode, config, refState, juliaCx, juliaCy, juliaBailout2,
                  sampleWeights, outIterations, cancelToken, subpixelSamples, wasCanceled);
        if (!ok)
        {
            return false;
        }
        if (wasCanceled)
        {
            return true;
        }

        outElapsedMs = std::chrono::duration<double, std::milli>(
            std::chrono::high_resolution_clock::now() - startTime).count();
        return true;
    }
}
