#pragma once
#include "ColorTheme.h"
#include "JuliaView.h"
#include "MandelbrotEngine.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace Mandelbrot
{
    struct ImageResolution
    {
        int width;
        int height;
        const wchar_t* label;
        const wchar_t* fileSuffix;
    };

    inline constexpr std::array<ImageResolution, 6> ImageResolutions{{
        {  1280,  720, L"720p - 1280 x 720",       L"720p"  },
        {  1920, 1080, L"1080p - 1920 x 1080",     L"1080p" },
        {  2560, 1440, L"1440p - 2560 x 1440",     L"1440p" },
        {  3840, 2160, L"4K UHD - 3840 x 2160",    L"4K"    },
        {  7680, 4320, L"8K UHD - 7680 x 4320",    L"8K"    },
        { 15360, 8640, L"16K UHD - 15360 x 8640",  L"16K"   }
    }};

    inline constexpr int DefaultStillImageWidth = 3840;
    inline constexpr int DefaultStillImageHeight = 2160;
    inline constexpr int MaxStillImageDimension = 16384;
    // Covers 16K UHD landscape (15360x8640), portrait (8640x15360), True 16K (16384x9216), and 12K square.
    inline constexpr uint64_t MaxStillImagePixels = 16384ULL * 9216ULL;

    struct ImagePlan
    {
        FractalConfig view;
        int width{ DefaultStillImageWidth };
        int height{ DefaultStillImageHeight };
        ColorTheme theme;
        float frequency{ 1.0f };
        float phase{ 0.0f };
        bool invert{ false };
        bool useGpu{ true };
        uint32_t interior{ 0xFF000000 };
        DirectionalLightingParams lighting{};
        bool histogramEqualize{ false };

        double Megapixels() const noexcept
        {
            if (width <= 0 || height <= 0) return 0.0;
            return (static_cast<double>(width) * static_cast<double>(height)) / 1e6;
        }

        FractalConfig RenderCamera() const
        {
            auto camera = view;
            camera.width = width;
            camera.height = height;
            camera.renderStride = 1;
            camera.edgeRefine = false;
            return camera;
        }

        void Validate() const
        {
            if (width < 1 || height < 1 ||
                width > MaxStillImageDimension || height > MaxStillImageDimension ||
                static_cast<uint64_t>(width) * static_cast<uint64_t>(height) > MaxStillImagePixels)
            {
                throw std::invalid_argument(
                    "Invalid image resolution (max 16384 per side and 151 MP, e.g. 15360x8640 for 16K UHD).");
            }
            if (!std::isfinite(view.zoom) || view.zoom < MandelbrotEngine::MinZoom || view.zoom > MandelbrotEngine::MaxZoom ||
                view.maxIterations < 1 ||
                !std::isfinite(view.hpCenterX.ToDouble()) || !std::isfinite(view.hpCenterY.ToDouble()) ||
                !std::isfinite(frequency) || !(frequency > 0.0f) || !std::isfinite(phase))
            {
                throw std::invalid_argument("Invalid image view coordinates, zoom, iteration budget, or palette parameters.");
            }
            if (view.juliaSet)
            {
                if (!SupportsJuliaCompanion(view.fractalType))
                {
                    throw std::invalid_argument("Julia mode is only supported for Mandelbrot and Burning Ship.");
                }
                if (!std::isfinite(view.juliaX.ToDouble()) || !std::isfinite(view.juliaY.ToDouble()))
                {
                    throw std::invalid_argument("Invalid Julia parameter coordinates.");
                }
            }
            if (!std::isfinite(lighting.azimuthDeg) || !std::isfinite(lighting.elevationDeg) || !std::isfinite(lighting.strength) ||
                lighting.elevationDeg < DirectionalLightingParams::MinElevationDeg ||
                lighting.elevationDeg > DirectionalLightingParams::MaxElevationDeg ||
                lighting.strength < DirectionalLightingParams::MinStrength ||
                lighting.strength > DirectionalLightingParams::MaxStrength)
            {
                throw std::invalid_argument("Invalid 3D directional lighting parameters.");
            }
        }
    };

    struct ImagePreview
    {
        int width{};
        int height{};
        int completedRows{};
        int totalRows{};
        std::vector<uint32_t> pixels;
    };

    struct ImageProgress
    {
        int completedRows{};
        int totalRows{};
        bool finished{};
        bool canceled{};
        bool finalizing{};
        std::wstring error;
        double elapsedSeconds{};
    };

    // Accumulates full-resolution horizontal bands into a bounded-memory progressive BGRA thumbnail.
    class ProgressiveImagePreviewBuilder
    {
    public:
        void Reset(int fullWidth, int fullHeight, int maxPreviewWidth = 960, int maxPreviewHeight = 540);
        void AddBand(int globalRow, int rows, const uint32_t* bgraPixels);
        ImagePreview Snapshot() const;

        int PreviewWidth() const noexcept { return m_previewWidth; }
        int PreviewHeight() const noexcept { return m_previewHeight; }

    private:
        int m_fullWidth{};
        int m_fullHeight{};
        int m_previewWidth{};
        int m_previewHeight{};
        int m_completedRows{};
        std::vector<uint64_t> m_sumB;
        std::vector<uint64_t> m_sumG;
        std::vector<uint64_t> m_sumR;
        std::vector<uint32_t> m_counts;
        std::vector<uint32_t> m_pixels;
    };

    // Computes a memory- and TDR-safe horizontal strip height for banded still-image rendering.
    int ComputeStillImageBandRows(
        const FractalConfig& camera,
        bool useGpu,
        int requestedBandRows = 0) noexcept;

    // Streams full-resolution horizontal bands (with seamless 3x3 halo rows for AA and 3D lighting)
    // to `onBand(globalRow, rows, bgraPixels)` using GPU strip readback with automatic CPU fallback.
    // Returns true if all rows completed, or false if canceled or aborted by `onBand`.
    bool RenderImageBands(
        const ImagePlan& plan,
        const std::function<bool(int, int, const uint32_t*)>& onBand,
        const std::atomic<bool>& cancel,
        const std::function<void(int, int)>& progress = {},
        int bandRows = 0,
        MandelbrotEngine* sharedEngine = nullptr);

    // Renders a still image into a contiguous BGRA pixel buffer using RenderImageBands.
    std::vector<uint32_t> RenderStillImage(
        const ImagePlan& plan,
        const std::atomic<bool>& cancel,
        const std::function<void(float)>& progress = {},
        int bandRows = 0,
        MandelbrotEngine* sharedEngine = nullptr);

    // Writes a contiguous BGRA pixel buffer atomically to a PNG file via a temporary staging file.
    void WritePngFile(
        const std::wstring& destination,
        int width,
        int height,
        const uint32_t* bgraPixels);

    // Background worker that renders a high-resolution still image band-by-band directly into
    // a streaming WIC PNG encoder, maintaining bounded RAM even at 16K UHD (15360 x 8640).
    class ImageExporter
    {
    public:
        ImageExporter(ImagePlan plan, std::wstring destination);
        ~ImageExporter();

        ImageExporter(const ImageExporter&) = delete;
        ImageExporter& operator=(const ImageExporter&) = delete;

        void Cancel();
        void Stop();
        ImageProgress Progress() const;
        std::optional<ImagePreview> TakePreview();

    private:
        void Run(ImagePlan plan, std::wstring destination);

        std::atomic<bool> m_cancel{};
        std::atomic<int> m_completedRows{};
        std::atomic<bool> m_finalizing{};
        int m_totalRows{};
        std::chrono::steady_clock::time_point m_startTime{};
        std::chrono::steady_clock::time_point m_endTime{};
        mutable std::mutex m_mutex;
        std::optional<ImagePreview> m_preview;
        bool m_finished{};
        bool m_canceled{};
        std::wstring m_error;
        std::thread m_worker;
    };
}
