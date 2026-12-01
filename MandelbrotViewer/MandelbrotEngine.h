#pragma once
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#include "AutoExplore.h"
#include "DeepReferenceCache.h"
#include "FractalCatalog.h"
#include "FractalConfig.h"
#include "PixelSampling.h"
#include "ViewportNavigation.h"

namespace Mandelbrot
{
    class ColorTheme;
    struct DirectionalLightingParams;
    struct HistogramCdf;
    class GpuFractalSolver;
    struct GpuBandSkipRect;
    struct GpuMovieShutterParams;
    using MandelbrotConfig = FractalConfig;

    class MandelbrotEngine
    {
    public:
        static constexpr double DeepZoomThreshold = Mandelbrot::DeepZoomThreshold;
        static constexpr double MaxZoom = Mandelbrot::MaxZoom;
        static constexpr double MinZoom = Mandelbrot::MinZoom;

        using ExecutionMode = Mandelbrot::ExecutionMode;
        using ComplexOrbitPt = ComplexOrbitPoint;

        MandelbrotEngine();
        explicit MandelbrotEngine(ExecutionMode mode, bool allowSoftwareGpu = false);
        ~MandelbrotEngine();
        MandelbrotEngine(const MandelbrotEngine& other);
        MandelbrotEngine& operator=(const MandelbrotEngine& other);
        MandelbrotEngine(MandelbrotEngine&& other) noexcept;
        MandelbrotEngine& operator=(MandelbrotEngine&& other) noexcept;

        ExecutionMode GetExecutionMode() const noexcept { return m_executionMode; }
        void SetExecutionMode(ExecutionMode mode) noexcept { m_executionMode = mode; }
        bool IsGpuAvailable();

        // Computes fractional iteration values into outIterations (size: width * height)
        // Optional sparse subpixel samples refine boundaries and detailed regions. Center
        // samples stay unchanged for navigation; elapsed time includes the additional work.
        double Compute(
            const FractalConfig& config,
            std::vector<float>& outIterations,
            const std::atomic<bool>* cancelToken = nullptr,
            std::vector<SubpixelSamples>* subpixelSamples = nullptr);

        // High-precision Perturbation Theory & Dynamic Rebasing solver for deep zooms
        double ComputeDeepZoom(
            const FractalConfig& config,
            const BigFloat& centerX,
            const BigFloat& centerY,
            std::vector<float>& outIterations,
            const std::atomic<bool>* cancelToken = nullptr,
            std::vector<SubpixelSamples>* subpixelSamples = nullptr);

        // Prepares and caches the reference orbit and BLA table for a full-frame deep view
        // before rendering horizontal movie bands.
        void PrepareDeepReference(
            const FractalConfig& config,
            const std::atomic<bool>* cancelToken = nullptr);

        // Configures a precision floor and optional fixed target anchor for deep-zoom movie export.
        void SetMovieReferenceHint(
            double maxZoom,
            const BigFloat* anchorX = nullptr,
            const BigFloat* anchorY = nullptr) noexcept;
        void ClearMovieReferenceHint() noexcept;
        void InvalidateDeepCache() noexcept;

        // Fused GPU movie frame rendering helpers (boundary detection, DispatchIndirect 4x
        // subpixels, supersampled palette coloring, and optional radial shutter blur on GPU).
        static void PrecompileGpuShaders(const std::atomic<bool>* cancelToken = nullptr);
        bool CanUseGpu(const FractalConfig& config);
        bool TryRenderInteractiveGpuFrame(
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
            double& outElapsedMs);
        bool BeginGpuMovieFrame(int width, int height, bool enableShutterBlur = false, bool allowFullFrameAccum = true);
        bool RenderGpuMovieBand(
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
            const std::atomic<bool>* cancelToken = nullptr,
            bool keyframeOversampled = false,
            const GpuBandSkipRect* bandSkip = nullptr,
            const DirectionalLightingParams* lighting = nullptr,
            const HistogramCdf* histogramCdf = nullptr);
        bool FinishGpuMovieFrame(
            int width,
            int height,
            uint32_t* outPixels,
            const GpuMovieShutterParams* shutterParams = nullptr);
        void AbortGpuMovieFrame() noexcept;
        void SetGpuMultiPassSubpixelsEnabled(bool enabled) noexcept;
        void SetGpuMultiPassSubpixelBatchLimit(size_t maxRays) noexcept;
        void SetGpuFullFrameAccumMaxPixels(size_t maxPixels) noexcept;
        size_t GetGpuFullFrameAccumMaxPixels() const noexcept;
        bool LastGpuMovieFrameUsedFullAccum() const noexcept;
        void SetGpuKeyframeSubpixelBudgetEnabled(bool enabled) noexcept { m_gpuKeyframeSubpixelBudget = enabled; }
        bool IsGpuKeyframeSubpixelBudgetEnabled() const noexcept { return m_gpuKeyframeSubpixelBudget; }
        void SetGpuSinglePassSkipRectEnabled(bool enabled) noexcept { m_gpuSinglePassSkipRect = enabled; }
        bool IsGpuSinglePassSkipRectEnabled() const noexcept { return m_gpuSinglePassSkipRect; }

        static void ZoomViewport(
            FractalConfig& config,
            double factor,
            double pivotPx,
            double pivotPy);

        static void PanViewport(
            FractalConfig& config,
            const BigFloat& startX,
            const BigFloat& startY,
            double deltaPx,
            double deltaPy);

        static bool StepZoomAnimation(
            FractalConfig& config,
            const BigFloat& targetX,
            const BigFloat& targetY,
            double zoomFactor,
            double panBlend = 1.0);

        static bool ShouldRetargetZoom(
            const FractalConfig& config,
            const std::vector<float>& iterations,
            const BigFloat& targetX,
            const BigFloat& targetY);

        static bool PickInterestingTarget(
            const FractalConfig& config,
            const std::vector<float>& iterations,
            BigFloat& outTargetX,
            BigFloat& outTargetY,
            uint64_t randomSeed = 0);

        static int RecommendMaxIterations(
            double zoom,
            FractalType type,
            int baseIterations = 300);

        static void ScreenToComplex(
            double px, double py,
            int width, int height,
            double centerX, double centerY, double zoom,
            double& outCx, double& outCy);

        static void ComplexToScreen(
            double cx, double cy,
            int width, int height,
            double centerX, double centerY, double zoom,
            double& outPx, double& outPy);

    private:
        GpuFractalSolver& EnsureGpuSolver();

        ExecutionMode m_executionMode{ ExecutionMode::Automatic };
        bool m_allowSoftwareGpu{ false };
        bool m_gpuMultiPassSubpixelsEnabled{ true };
        size_t m_gpuMultiPassSubpixelBatchLimit{ 0 };
        size_t m_gpuFullFrameAccumMaxPixels{ 0 };
        bool m_gpuKeyframeSubpixelBudget{ true };
        bool m_gpuSinglePassSkipRect{ true };
        std::vector<float> m_sampleWeights;
        DeepReferenceCache m_deepCache;
        std::unique_ptr<GpuFractalSolver> m_gpuSolver;
    };

    // RAII guard for BeginGpuMovieFrame/FinishGpuMovieFrame that clears GPU full-frame
    // accumulation state on cancellation, band failure, or exception.
    class ScopedGpuMovieFrame
    {
    public:
        ScopedGpuMovieFrame(
            MandelbrotEngine& engine,
            int width,
            int height,
            bool enableShutterBlur = false,
            bool allowFullFrameAccum = true)
            : m_engine(&engine)
            , m_active(engine.BeginGpuMovieFrame(width, height, enableShutterBlur, allowFullFrameAccum))
        {
        }

        ~ScopedGpuMovieFrame() noexcept
        {
            if (m_active && m_engine)
            {
                m_engine->AbortGpuMovieFrame();
            }
        }

        ScopedGpuMovieFrame(const ScopedGpuMovieFrame&) = delete;
        ScopedGpuMovieFrame& operator=(const ScopedGpuMovieFrame&) = delete;

        explicit operator bool() const noexcept { return m_active; }

        bool Finish(
            int width,
            int height,
            uint32_t* outPixels,
            const GpuMovieShutterParams* shutterParams = nullptr)
        {
            if (!m_active || !m_engine) return false;
            m_active = false;
            return m_engine->FinishGpuMovieFrame(width, height, outPixels, shutterParams);
        }

    private:
        MandelbrotEngine* m_engine{ nullptr };
        bool m_active{ false };
    };
}
