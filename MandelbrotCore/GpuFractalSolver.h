#pragma once
#include "DeepReferenceCache.h"
#include "FractalConfig.h"
#include "PixelSampling.h"
#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

namespace Mandelbrot
{
    inline constexpr double GpuPerturbationThreshold = 16.0;

    struct GpuSkipRect
    {
        int x0{ 0 };
        int y0{ 0 };
        int x1{ 0 };
        int y1{ 0 };

        constexpr bool IsValid() const noexcept { return x0 < x1 && y0 < y1; }
    };

    struct GpuBandSkipRect
    {
        // Visible-row coordinates [0, visibleRows) skipped by boundary detection and color resolve.
        GpuSkipRect visible{};
        // Band-local coordinates [0, bandConfig.height) skipped by primary evaluation. Must stay
        // inset by 1 pixel inside every non-border edge of `visible` so 3x3 neighborhoods are exact.
        GpuSkipRect primary{};
    };

    struct GpuMovieColorParams
    {
        const uint32_t* lutData{ nullptr }; // ColorTheme::LUT_SIZE (4096) BGRA entries
        uint32_t avgRgb{ 0 };
        float frequency{ 1.0f };
        float phaseOffset{ 0.0f };
        bool invert{ false };
        uint32_t interiorColor{ 0xFF000000 };
        bool keyframeOversampled{ false };
        float lightDirX{ 0.0f };
        float lightDirY{ 0.0f };
        float lightDirZ{ 1.0f };
        float lightStrength{ 0.0f };
        const float* histCdfData{ nullptr }; // HistogramCdf::kTableSize (1025) floats
        float histMin{ 0.0f };
        float histInvSpan{ 0.0f };
    };

    struct GpuMovieShutterParams
    {
        static constexpr uint32_t kMaxTaps = 7;

        uint32_t tapCount{ 0 };
        float shiftX[kMaxTaps]{};
        float shiftY[kMaxTaps]{};
        float scale[kMaxTaps]{};
    };

    // DirectCompute (D3D11 cs_5_0) fractal solver supporting shallow FP32 evaluation,
    // high-occupancy LDS perturbation, single-precision and FloatExp Bivariate Linear
    // Approximation (BLA) skipping, batched 4x subpixel boundary refinement, and fused
    // GPU supersampled palette coloring + analytical radial shutter blur.
    class GpuFractalSolver
    {
    public:
        explicit GpuFractalSolver(bool allowSoftwareAdapter = false);
        ~GpuFractalSolver();

        GpuFractalSolver(const GpuFractalSolver&) = delete;
        GpuFractalSolver& operator=(const GpuFractalSolver&) = delete;

        bool IsAvailable() const noexcept;
        bool IsUsingSoftwareAdapter() const noexcept;
        bool CanSupportConfig(const FractalConfig& config) const noexcept;
        static void PrecompileShaders(const std::atomic<bool>* cancelToken = nullptr);
        void SetMultiPassSubpixelsEnabled(bool enabled) noexcept;
        void SetMultiPassSubpixelBatchLimit(size_t maxRays) noexcept;
        void SetFullFrameAccumMaxPixels(size_t maxPixels) noexcept;
        bool LastMovieFrameUsedFullAccum() const noexcept;

        // Pre-computes and uploads the full-frame reference orbit and GPU BLA table
        // so horizontal render bands share identical skip radii without re-uploading.
        void PrepareReference(
            const FractalConfig& config,
            DeepReferenceCache& referenceCache,
            const std::atomic<bool>* cancelToken = nullptr);

        // Returns true if the frame was rendered on the GPU (or canceled cleanly while doing so).
        // Returns false if the configuration should fall back to the CPU solver.
        bool TryCompute(
            const FractalConfig& config,
            const BigFloat& centerX,
            const BigFloat& centerY,
            DeepReferenceCache& referenceCache,
            std::vector<float>& sampleWeights,
            std::vector<float>& outIterations,
            const std::atomic<bool>* cancelToken,
            std::vector<SubpixelSamples>* subpixelSamples,
            double& outElapsedMs);

        // Fused interactive GPU render: runs primary evaluation, GPU boundary 4x subpixels,
        // and palette/lighting/histogram coloring in VRAM, returning BGRA pixels (and
        // optionally primary iterations for auto-retarget or live recoloring) with a single
        // end-of-frame GPU wait. Returns false if the caller should fall back to TryCompute.
        bool TryRenderInteractiveFrame(
            const FractalConfig& config,
            const BigFloat& centerX,
            const BigFloat& centerY,
            DeepReferenceCache& referenceCache,
            const GpuMovieColorParams& colorParams,
            bool buildHistogram,
            std::vector<uint32_t>& outPixels,
            std::vector<float>* outIterations,
            const std::atomic<bool>* cancelToken,
            double& outElapsedMs);

        // Fused GPU-resident movie frame pipeline: keeps iteration, boundary detection,
        // DispatchIndirect 4x subpixel evaluation, palette coloring, and optional radial
        // shutter motion blur entirely on the GPU with a single final BGRA readback.
        bool BeginMovieFrame(int width, int height, bool enableShutterBlur = false, bool allowFullFrameAccum = true);

        bool RenderMovieBand(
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
            const GpuBandSkipRect* bandSkip = nullptr);

        bool EndMovieFrame(
            int width,
            int height,
            uint32_t* outFramePixels,
            const GpuMovieShutterParams* shutterParams = nullptr);

        void AbortMovieFrame() noexcept;

    private:
        struct Impl;
        std::unique_ptr<Impl> m_impl;
    };
}
