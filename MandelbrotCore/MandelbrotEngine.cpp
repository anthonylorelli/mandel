#include "MandelbrotEngine.h"
#include "ColorTheme.h"
#include "DeepZoomSolver.h"
#include "FractalFormulas.h"
#include "GpuFractalSolver.h"
#include "GpuSolverTypes.h"
#include "JuliaSolver.h"
#include "MandelbrotSimd.h"
#include "RenderPass.h"
#include "ViewportTransform.h"
#include <algorithm>
#include <chrono>
#include <cmath>

namespace Mandelbrot
{
    MandelbrotEngine::MandelbrotEngine() = default;

    MandelbrotEngine::MandelbrotEngine(ExecutionMode mode, bool allowSoftwareGpu)
        : m_executionMode(mode)
        , m_allowSoftwareGpu(allowSoftwareGpu)
    {
    }

    MandelbrotEngine::~MandelbrotEngine() = default;

    MandelbrotEngine::MandelbrotEngine(const MandelbrotEngine& other)
        : m_executionMode(other.m_executionMode)
        , m_allowSoftwareGpu(other.m_allowSoftwareGpu)
        , m_gpuMultiPassSubpixelsEnabled(other.m_gpuMultiPassSubpixelsEnabled)
        , m_gpuMultiPassSubpixelBatchLimit(other.m_gpuMultiPassSubpixelBatchLimit)
        , m_gpuFullFrameAccumMaxPixels(other.m_gpuFullFrameAccumMaxPixels)
        , m_gpuKeyframeSubpixelBudget(other.m_gpuKeyframeSubpixelBudget)
        , m_gpuSinglePassSkipRect(other.m_gpuSinglePassSkipRect)
        , m_sampleWeights(other.m_sampleWeights)
        , m_deepCache(other.m_deepCache)
    {
    }

    MandelbrotEngine& MandelbrotEngine::operator=(const MandelbrotEngine& other)
    {
        if (this != &other)
        {
            m_executionMode = other.m_executionMode;
            m_allowSoftwareGpu = other.m_allowSoftwareGpu;
            m_gpuMultiPassSubpixelsEnabled = other.m_gpuMultiPassSubpixelsEnabled;
            m_gpuMultiPassSubpixelBatchLimit = other.m_gpuMultiPassSubpixelBatchLimit;
            m_gpuFullFrameAccumMaxPixels = other.m_gpuFullFrameAccumMaxPixels;
            m_gpuKeyframeSubpixelBudget = other.m_gpuKeyframeSubpixelBudget;
            m_gpuSinglePassSkipRect = other.m_gpuSinglePassSkipRect;
            m_sampleWeights = other.m_sampleWeights;
            m_deepCache = other.m_deepCache;
            m_gpuSolver.reset();
        }
        return *this;
    }

    MandelbrotEngine::MandelbrotEngine(MandelbrotEngine&& other) noexcept = default;
    MandelbrotEngine& MandelbrotEngine::operator=(MandelbrotEngine&& other) noexcept = default;

    GpuFractalSolver& MandelbrotEngine::EnsureGpuSolver()
    {
        if (!m_gpuSolver)
        {
            m_gpuSolver = std::make_unique<GpuFractalSolver>(m_allowSoftwareGpu);
            m_gpuSolver->SetMultiPassSubpixelsEnabled(m_gpuMultiPassSubpixelsEnabled);
            m_gpuSolver->SetMultiPassSubpixelBatchLimit(m_gpuMultiPassSubpixelBatchLimit);
            m_gpuSolver->SetFullFrameAccumMaxPixels(m_gpuFullFrameAccumMaxPixels);
        }
        return *m_gpuSolver;
    }

    bool MandelbrotEngine::IsGpuAvailable()
    {
        return EnsureGpuSolver().IsAvailable();
    }

    double MandelbrotEngine::Compute(
        const FractalConfig& config,
        std::vector<float>& outIterations,
        const std::atomic<bool>* cancelToken,
        std::vector<SubpixelSamples>* subpixelSamples)
    {
        if (subpixelSamples) subpixelSamples->clear();
        if (config.width <= 0 || config.height <= 0) return 0.0;
        detail::EnsureOpenMpAllCores();

        if (m_executionMode == ExecutionMode::Gpu)
        {
            double gpuElapsedMs = 0.0;
            if (EnsureGpuSolver().TryCompute(
                config, config.hpCenterX, config.hpCenterY, m_deepCache, m_sampleWeights,
                outIterations, cancelToken, subpixelSamples, gpuElapsedMs))
            {
                return gpuElapsedMs;
            }
        }

        [[maybe_unused]] const ExecutionMode cpuMode =
            (m_executionMode == ExecutionMode::Scalar) ? ExecutionMode::Scalar : ExecutionMode::Automatic;

        if (config.juliaSet)
        {
            return ComputeJuliaSet(config, outIterations, m_sampleWeights, cancelToken, subpixelSamples);
        }

        if (config.zoom >= DeepZoomThreshold)
        {
            return ComputeDeepZoomFrame(
                config, config.hpCenterX, config.hpCenterY, cpuMode, m_deepCache,
                m_sampleWeights, outIterations, cancelToken, subpixelSamples);
        }

        const auto startTime = std::chrono::high_resolution_clock::now();

        const int width = config.width;
        const int height = config.height;
        const int maxIter = config.maxIterations;
        const bool smooth = config.smooth;
        const FractalType type = config.fractalType;

        const size_t totalPixels = static_cast<size_t>(width) * static_cast<size_t>(height);
        if (outIterations.size() != totalPixels)
        {
            outIterations.resize(totalPixels);
        }

        const auto vt = ViewportTransform::FromRenderConfig(config);
        const double centerX = config.CenterX();
        const double centerY = config.CenterY();
        const double dx = vt.step;
        const double dy = vt.step;
        const double halfW = static_cast<double>(width) * 0.5;
        const double halfH = static_cast<double>(height) * 0.5;

        const ColoringMode coloringMode = config.coloringMode;
        const InteriorColoringMode interiorMode = config.interiorColoringMode;
        const double logDemRefStep = ComputeDemLogRefStep(config);

        auto evalStandardPixel = [&](double px, double py) -> float
        {
            if (cancelToken && cancelToken->load(std::memory_order_relaxed)) return -1.0f;
            const double cy = centerY + (halfH - (static_cast<double>(py) + 0.5)) * dy;
            const double cx = centerX + ((static_cast<double>(px) + 0.5) - halfW) * dx;
            return detail::EvalStandardPoint(type, cx, cy, maxIter, smooth, coloringMode, interiorMode, logDemRefStep);
        };

        if (cpuMode == ExecutionMode::Automatic &&
            type == FractalType::Mandelbrot &&
            coloringMode == ColoringMode::EscapeTime &&
            interiorMode == InteriorColoringMode::Solid &&
            config.renderStride <= 1)
        {
            constexpr int kSegmentWidth = 64;
            const int segmentsPerRow = std::max(1, (width + kSegmentWidth - 1) / kSegmentWidth);
            const int totalSegments = height * segmentsPerRow;
            #pragma omp parallel for schedule(dynamic, 1)
            for (int seg = 0; seg < totalSegments; ++seg)
            {
                if (cancelToken && cancelToken->load(std::memory_order_relaxed)) continue;
                const int py = seg / segmentsPerRow;
                const int pxStart = (seg % segmentsPerRow) * kSegmentWidth;
                const int pxEnd = std::min(width, pxStart + kSegmentWidth);
                float* row = outIterations.data() + static_cast<size_t>(py) * width;
                const double cy = centerY + (halfH - (static_cast<double>(py) + 0.5)) * dy;
                int px = pxStart;
                auto tryCertifyRemainder = [&]() noexcept
                {
                    auto tryCertify = [&](int count) noexcept -> bool
                    {
                        const int firstP = px, lastP = px + count - 1;
                        const double midCx = centerX + ((0.5 * (firstP + lastP) + 0.5) - halfW) * dx;
                        const double halfSpan = 0.5 * static_cast<double>(lastP - firstP) * dx;
                        if (!detail::CertifyMandelbrotStandardInteriorStrip(midCx, cy, halfSpan, maxIter)) return false;
                        std::fill(row + firstP, row + lastP + 1, -1.0f);
                        px += count;
                        return true;
                    };
                    if (tryCertify(std::min(16, pxEnd - px)) && px + 8 <= pxEnd)
                    {
                        tryCertify(pxEnd - px);
                    }
                };
#if defined(_M_ARM64)
                while (px + 3 < pxEnd)
                {
                    if (cancelToken && cancelToken->load(std::memory_order_relaxed)) break;
                    const double cxCoords[4]{
                        centerX + ((static_cast<double>(px) + 0.5) - halfW) * dx,
                        centerX + ((static_cast<double>(px + 1) + 0.5) - halfW) * dx,
                        centerX + ((static_cast<double>(px + 2) + 0.5) - halfW) * dx,
                        centerX + ((static_cast<double>(px + 3) + 0.5) - halfW) * dx
                    };
                    const int quadSteps = detail::EvalMandelbrotQuad(cxCoords, cy, cy, maxIter, smooth, row + px);
                    const bool allInterior = row[px] < 0.0f && row[px + 1] < 0.0f &&
                        row[px + 2] < 0.0f && row[px + 3] < 0.0f;
                    px += 4;
                    if (allInterior && px + 8 <= pxEnd && quadSteps * ((pxEnd - px) / 4) >= maxIter * 2)
                    {
                        tryCertifyRemainder();
                    }
                }
                for (; px + 1 < pxEnd; px += 2)
                {
                    if (cancelToken && cancelToken->load(std::memory_order_relaxed)) break;
                    const double x0 = centerX + ((static_cast<double>(px) + 0.5) - halfW) * dx;
                    const double x1 = centerX + ((static_cast<double>(px + 1) + 0.5) - halfW) * dx;
                    detail::EvalMandelbrotPair(x0, x1, cy, maxIter, smooth, row + px);
                }
                if (px < pxEnd) row[px] = evalStandardPixel(px, py);
#else
                int consecutiveInterior = 0;
                while (px < pxEnd)
                {
                    if (cancelToken && cancelToken->load(std::memory_order_relaxed)) break;
                    const float val = evalStandardPixel(px, py);
                    row[px] = val;
                    ++px;
                    if (val < 0.0f)
                    {
                        ++consecutiveInterior;
                        if (consecutiveInterior >= 4 && maxIter >= 64 && px + 8 <= pxEnd)
                        {
                            tryCertifyRemainder();
                            consecutiveInterior = 0;
                        }
                    }
                    else
                    {
                        consecutiveInterior = 0;
                    }
                }
#endif
            }
        }
        else
        {
            detail::ExecuteRenderPass(
                width,
                height,
                config.renderStride,
                config.edgeRefine,
                smooth,
                type,
                outIterations,
                cancelToken,
                evalStandardPixel);
        }

#if defined(_M_ARM64)
        if (cpuMode == ExecutionMode::Automatic &&
            type == FractalType::Mandelbrot &&
            coloringMode == ColoringMode::EscapeTime &&
            interiorMode == InteriorColoringMode::Solid)
        {
            detail::RefineSubpixelsQuads(width, height, smooth, type, outIterations, m_sampleWeights,
                subpixelSamples, cancelToken,
                [&](double px0, double px1, double py0, double py1, float outSamples[4])
                {
                    const double cy0 = centerY + (halfH - (py0 + 0.5)) * dy;
                    const double cy1 = centerY + (halfH - (py1 + 0.5)) * dy;
                    const double x0 = centerX + ((px0 + 0.5) - halfW) * dx;
                    const double x1 = centerX + ((px1 + 0.5) - halfW) * dx;
                    const double cxCoords[4]{ x0, x1, x0, x1 };
                    detail::EvalMandelbrotQuad(cxCoords, cy0, cy1, maxIter, smooth, outSamples);
                });
        }
        else
#endif
        {
            detail::RefineSubpixels(width, height, smooth, type, outIterations, m_sampleWeights,
                subpixelSamples, cancelToken, evalStandardPixel);
        }

        const auto endTime = std::chrono::high_resolution_clock::now();
        const std::chrono::duration<double, std::milli> elapsed = endTime - startTime;
        return elapsed.count();
    }

    double MandelbrotEngine::ComputeDeepZoom(
        const FractalConfig& config,
        const BigFloat& centerX,
        const BigFloat& centerY,
        std::vector<float>& outIterations,
        const std::atomic<bool>* cancelToken,
        std::vector<SubpixelSamples>* subpixelSamples)
    {
        detail::EnsureOpenMpAllCores();
        if (m_executionMode == ExecutionMode::Gpu)
        {
            double gpuElapsedMs = 0.0;
            if (EnsureGpuSolver().TryCompute(
                config, centerX, centerY, m_deepCache, m_sampleWeights,
                outIterations, cancelToken, subpixelSamples, gpuElapsedMs))
            {
                return gpuElapsedMs;
            }
        }
        [[maybe_unused]] const ExecutionMode cpuMode =
            (m_executionMode == ExecutionMode::Scalar) ? ExecutionMode::Scalar : ExecutionMode::Automatic;
        return ComputeDeepZoomFrame(
            config, centerX, centerY, cpuMode, m_deepCache,
            m_sampleWeights, outIterations, cancelToken, subpixelSamples);
    }

    void MandelbrotEngine::PrepareDeepReference(
        const FractalConfig& config,
        const std::atomic<bool>* cancelToken)
    {
        if (m_executionMode == ExecutionMode::Gpu)
        {
            auto& solver = EnsureGpuSolver();
            if (solver.IsAvailable())
            {
                solver.PrepareReference(config, m_deepCache, cancelToken);
                return;
            }
        }
        [[maybe_unused]] const ExecutionMode cpuMode =
            (m_executionMode == ExecutionMode::Scalar) ? ExecutionMode::Scalar : ExecutionMode::Automatic;
        m_deepCache.Prepare(config, cpuMode, cancelToken);
    }

    void MandelbrotEngine::SetMovieReferenceHint(
        double maxZoom,
        const BigFloat* anchorX,
        const BigFloat* anchorY) noexcept
    {
        m_deepCache.SetMovieHint(maxZoom, anchorX, anchorY);
    }

    void MandelbrotEngine::ClearMovieReferenceHint() noexcept
    {
        m_deepCache.ClearMovieHint();
    }

    void MandelbrotEngine::InvalidateDeepCache() noexcept
    {
        m_deepCache.Invalidate();
    }

    void MandelbrotEngine::PrecompileGpuShaders(const std::atomic<bool>* cancelToken)
    {
        GpuFractalSolver::PrecompileShaders(cancelToken);
    }

    bool MandelbrotEngine::CanUseGpu(const FractalConfig& config)
    {
        return m_executionMode == ExecutionMode::Gpu && EnsureGpuSolver().CanSupportConfig(config);
    }

    bool MandelbrotEngine::TryRenderInteractiveGpuFrame(
        const FractalConfig& config,
        const ColorTheme& theme,
        float frequency,
        float phaseOffset,
        bool invert,
        uint32_t interiorColor,
        const DirectionalLightingParams* lighting,
        bool histogramEqualize,
        bool fastLiveSubpixels,
        std::vector<uint32_t>& outPixels,
        std::vector<float>* outIterations,
        const std::atomic<bool>* cancelToken,
        double& outElapsedMs)
    {
        outElapsedMs = 0.0;
        if (m_executionMode != ExecutionMode::Gpu || theme.Lut().size() != ColorTheme::LUT_SIZE)
        {
            return false;
        }
        detail::EnsureOpenMpAllCores();

        GpuMovieColorParams colorParams{};
        colorParams.lutData = theme.Lut().data();
        colorParams.avgRgb = theme.AverageRgb();
        colorParams.frequency = frequency;
        colorParams.phaseOffset = phaseOffset;
        colorParams.invert = invert;
        colorParams.interiorColor = interiorColor;
        colorParams.keyframeOversampled = fastLiveSubpixels;
        if (lighting && lighting->IsActive())
        {
            lighting->ComputeLightDirection(colorParams.lightDirX, colorParams.lightDirY, colorParams.lightDirZ);
            colorParams.lightStrength = std::clamp(lighting->strength, 0.0f, DirectionalLightingParams::MaxStrength);
        }

        return EnsureGpuSolver().TryRenderInteractiveFrame(
            config,
            config.hpCenterX,
            config.hpCenterY,
            m_deepCache,
            colorParams,
            histogramEqualize,
            outPixels,
            outIterations,
            cancelToken,
            outElapsedMs);
    }

    bool MandelbrotEngine::BeginGpuMovieFrame(int width, int height, bool enableShutterBlur, bool allowFullFrameAccum)
    {
        return m_executionMode == ExecutionMode::Gpu &&
            EnsureGpuSolver().BeginMovieFrame(width, height, enableShutterBlur, allowFullFrameAccum);
    }

    bool MandelbrotEngine::RenderGpuMovieBand(
        const FractalConfig& bandConfig,
        int topHalo,
        int visibleRows,
        int destRowOffset,
        const ColorTheme& theme,
        float frequency,
        float phaseOffset,
        bool invert,
        uint32_t interiorColor,
        uint32_t* ioBandPixels,
        const std::atomic<bool>* cancelToken,
        bool keyframeOversampled,
        const GpuBandSkipRect* bandSkip,
        const DirectionalLightingParams* lighting,
        const HistogramCdf* histogramCdf)
    {
        if (m_executionMode != ExecutionMode::Gpu || theme.Lut().size() != ColorTheme::LUT_SIZE)
        {
            return false;
        }

        GpuMovieColorParams colorParams{};
        colorParams.lutData = theme.Lut().data();
        colorParams.avgRgb = theme.AverageRgb();
        colorParams.frequency = frequency;
        colorParams.phaseOffset = phaseOffset;
        colorParams.invert = invert;
        colorParams.interiorColor = interiorColor;
        colorParams.keyframeOversampled = keyframeOversampled;
        if (lighting && lighting->IsActive())
        {
            lighting->ComputeLightDirection(colorParams.lightDirX, colorParams.lightDirY, colorParams.lightDirZ);
            colorParams.lightStrength = std::clamp(lighting->strength, 0.0f, DirectionalLightingParams::MaxStrength);
        }
        if (histogramCdf && histogramCdf->valid && histogramCdf->invSpan > 0.0f)
        {
            colorParams.histCdfData = histogramCdf->cdf.data();
            colorParams.histMin = histogramCdf->minVal;
            colorParams.histInvSpan = histogramCdf->invSpan;
        }

        return EnsureGpuSolver().RenderMovieBand(
            bandConfig,
            bandConfig.hpCenterX,
            bandConfig.hpCenterY,
            m_deepCache,
            topHalo,
            visibleRows,
            destRowOffset,
            colorParams,
            ioBandPixels,
            cancelToken,
            bandSkip);
    }

    bool MandelbrotEngine::FinishGpuMovieFrame(
        int width,
        int height,
        uint32_t* outPixels,
        const GpuMovieShutterParams* shutterParams)
    {
        if (m_executionMode != ExecutionMode::Gpu)
        {
            AbortGpuMovieFrame();
            return false;
        }
        return EnsureGpuSolver().EndMovieFrame(width, height, outPixels, shutterParams);
    }

    void MandelbrotEngine::AbortGpuMovieFrame() noexcept
    {
        if (m_gpuSolver)
        {
            m_gpuSolver->AbortMovieFrame();
        }
    }

    void MandelbrotEngine::SetGpuMultiPassSubpixelsEnabled(bool enabled) noexcept
    {
        m_gpuMultiPassSubpixelsEnabled = enabled;
        if (m_gpuSolver)
        {
            m_gpuSolver->SetMultiPassSubpixelsEnabled(enabled);
        }
    }

    void MandelbrotEngine::SetGpuMultiPassSubpixelBatchLimit(size_t maxRays) noexcept
    {
        m_gpuMultiPassSubpixelBatchLimit = maxRays;
        if (m_gpuSolver)
        {
            m_gpuSolver->SetMultiPassSubpixelBatchLimit(maxRays);
        }
    }

    void MandelbrotEngine::SetGpuFullFrameAccumMaxPixels(size_t maxPixels) noexcept
    {
        m_gpuFullFrameAccumMaxPixels = maxPixels;
        if (m_gpuSolver)
        {
            m_gpuSolver->SetFullFrameAccumMaxPixels(maxPixels);
        }
    }

    size_t MandelbrotEngine::GetGpuFullFrameAccumMaxPixels() const noexcept
    {
        return (m_gpuFullFrameAccumMaxPixels == 0)
            ? detail::kMaxFullFrameAccumPixels
            : std::min<size_t>(m_gpuFullFrameAccumMaxPixels, detail::kMaxFullFrameAccumPixels);
    }

    bool MandelbrotEngine::LastGpuMovieFrameUsedFullAccum() const noexcept
    {
        return m_gpuSolver ? m_gpuSolver->LastMovieFrameUsedFullAccum() : false;
    }

    void MandelbrotEngine::ZoomViewport(
        FractalConfig& config,
        double factor,
        double pivotPx,
        double pivotPy)
    {
        Mandelbrot::ZoomViewport(config, factor, pivotPx, pivotPy);
    }

    void MandelbrotEngine::PanViewport(
        FractalConfig& config,
        const BigFloat& startX,
        const BigFloat& startY,
        double deltaPx,
        double deltaPy)
    {
        Mandelbrot::PanViewport(config, startX, startY, deltaPx, deltaPy);
    }

    bool MandelbrotEngine::StepZoomAnimation(
        FractalConfig& config,
        const BigFloat& targetX,
        const BigFloat& targetY,
        double zoomFactor,
        double panBlend)
    {
        return Mandelbrot::StepZoomAnimation(config, targetX, targetY, zoomFactor, panBlend);
    }

    bool MandelbrotEngine::ShouldRetargetZoom(
        const FractalConfig& config,
        const std::vector<float>& iterations,
        const BigFloat& targetX,
        const BigFloat& targetY)
    {
        return Mandelbrot::ShouldRetargetZoom(config, iterations, targetX, targetY);
    }

    bool MandelbrotEngine::PickInterestingTarget(
        const FractalConfig& config,
        const std::vector<float>& iterations,
        BigFloat& outTargetX,
        BigFloat& outTargetY,
        uint64_t randomSeed)
    {
        return Mandelbrot::PickInterestingTarget(config, iterations, outTargetX, outTargetY, randomSeed);
    }

    int MandelbrotEngine::RecommendMaxIterations(
        double zoom,
        FractalType type,
        int baseIterations)
    {
        return Mandelbrot::RecommendMaxIterations(zoom, type, baseIterations);
    }

    void MandelbrotEngine::ScreenToComplex(
        double px, double py,
        int width, int height,
        double centerX, double centerY, double zoom,
        double& outCx, double& outCy)
    {
        Mandelbrot::ScreenToComplex(px, py, width, height, centerX, centerY, zoom, outCx, outCy);
    }

    void MandelbrotEngine::ComplexToScreen(
        double cx, double cy,
        int width, int height,
        double centerX, double centerY, double zoom,
        double& outPx, double& outPy)
    {
        Mandelbrot::ComplexToScreen(cx, cy, width, height, centerX, centerY, zoom, outPx, outPy);
    }
}
