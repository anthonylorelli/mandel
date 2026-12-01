#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>
#include <wincodec.h>
#include <wrl/client.h>
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "ole32.lib")
#endif

#include "ImageExport.h"
#include "GpuFractalSolver.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <limits>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <system_error>

namespace Mandelbrot
{
    namespace
    {
        struct ScopedExecutionMode
        {
            MandelbrotEngine& engine;
            ExecutionMode previous;
            ~ScopedExecutionMode() { engine.SetExecutionMode(previous); }
        };

#ifdef _WIN32
        struct Canceled {};

        void ThrowIfCanceled(const std::atomic<bool>& cancel)
        {
            if (cancel.load(std::memory_order_relaxed))
            {
                throw Canceled{};
            }
        }

        using Microsoft::WRL::ComPtr;

        void CheckWic(HRESULT hr, const char* context)
        {
            if (FAILED(hr))
            {
                std::ostringstream text;
                text << context << " (0x" << std::hex << static_cast<uint32_t>(hr) << ").";
                throw std::runtime_error(text.str());
            }
        }

        struct ScopedComInit
        {
            HRESULT status{ CoInitializeEx(nullptr, COINIT_MULTITHREADED) };
            DWORD ownerThread{ GetCurrentThreadId() };

            ScopedComInit()
            {
                if (FAILED(status) && status != RPC_E_CHANGED_MODE)
                {
                    CheckWic(status, "COM initialization failed");
                }
            }

            ~ScopedComInit() noexcept
            {
                if (SUCCEEDED(status) && GetCurrentThreadId() == ownerThread)
                {
                    CoUninitialize();
                }
            }
        };

        std::wstring ExceptionMessageToWide(const std::exception& error)
        {
            const std::string message(error.what());
            if (message.empty())
            {
                return L"Unexpected image export error.";
            }
            const int needed = MultiByteToWideChar(
                CP_UTF8, MB_ERR_INVALID_CHARS, message.data(), static_cast<int>(message.size()), nullptr, 0);
            if (needed > 0)
            {
                std::wstring out(static_cast<size_t>(needed), L'\0');
                MultiByteToWideChar(
                    CP_UTF8, MB_ERR_INVALID_CHARS, message.data(), static_cast<int>(message.size()), out.data(), needed);
                return out;
            }
            const int acpNeeded = MultiByteToWideChar(
                CP_ACP, 0, message.data(), static_cast<int>(message.size()), nullptr, 0);
            if (acpNeeded > 0)
            {
                std::wstring out(static_cast<size_t>(acpNeeded), L'\0');
                MultiByteToWideChar(
                    CP_ACP, 0, message.data(), static_cast<int>(message.size()), out.data(), acpNeeded);
                return out;
            }
            std::wstring fallback;
            fallback.reserve(message.size());
            for (unsigned char c : message) fallback.push_back(static_cast<wchar_t>(c));
            return fallback;
        }

        std::wstring ToExtendedWin32Path(const std::wstring& path)
        {
            if (path.empty() || path.rfind(L"\\\\?\\", 0) == 0 || path.rfind(L"\\\\.\\", 0) == 0)
            {
                return path;
            }
            const DWORD needed = GetFullPathNameW(path.c_str(), 0, nullptr, nullptr);
            if (needed == 0) return path;
            std::wstring full(needed, L'\0');
            const DWORD written = GetFullPathNameW(path.c_str(), needed, full.data(), nullptr);
            if (written == 0 || written >= needed) return path;
            full.resize(written);
            if (full.size() < 248) return full;
            if (full.rfind(L"\\\\", 0) == 0)
            {
                return L"\\\\?\\UNC\\" + full.substr(2);
            }
            return L"\\\\?\\" + full;
        }

        std::wstring CreateUniqueStagingFile(const std::wstring& destination)
        {
            const std::filesystem::path destPath(destination);
            const std::filesystem::path parentDir = destPath.parent_path();
            static std::atomic<uint64_t> sequence{};
            for (;;)
            {
                const std::wstring stagingName = L".mandel-" +
                    std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(++sequence) + L".tmp";
                const std::filesystem::path candidatePath = parentDir.empty()
                    ? std::filesystem::path(stagingName)
                    : (parentDir / stagingName);
                std::wstring staging = ToExtendedWin32Path(candidatePath.wstring());
                HANDLE handle = CreateFileW(
                    staging.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
                if (handle != INVALID_HANDLE_VALUE)
                {
                    CloseHandle(handle);
                    return staging;
                }
                if (GetLastError() != ERROR_FILE_EXISTS)
                {
                    throw std::system_error(GetLastError(), std::system_category(), "Cannot create PNG output");
                }
            }
        }

        // Streams horizontal BGRA scanline strips sequentially into a lossless PNG via WIC,
        // keeping memory bounded to a single band even at 16K UHD (15360 x 8640).
        class StreamingPngWriter
        {
        public:
            StreamingPngWriter(const std::wstring& path, int width, int height)
                : m_width(width)
                , m_height(height)
            {
                if (path.empty() || width < 1 || height < 1 ||
                    width > MaxStillImageDimension || height > MaxStillImageDimension)
                {
                    throw std::invalid_argument("Invalid PNG output path or dimensions.");
                }

                CheckWic(
                    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&m_factory)),
                    "Failed to initialize Windows Imaging Component");
                CheckWic(m_factory->CreateStream(&m_stream), "Failed to create WIC output stream");
                CheckWic(m_stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE), "Failed to open PNG output file");
                CheckWic(m_factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &m_encoder), "Failed to create PNG encoder");
                CheckWic(m_encoder->Initialize(m_stream.Get(), WICBitmapEncoderNoCache), "Failed to initialize PNG encoder");
                CheckWic(m_encoder->CreateNewFrame(&m_frame, nullptr), "Failed to create PNG frame");
                CheckWic(m_frame->Initialize(nullptr), "Failed to initialize PNG frame");
                CheckWic(m_frame->SetSize(static_cast<UINT>(width), static_cast<UINT>(height)), "Failed to set PNG dimensions");
                CheckWic(m_frame->SetResolution(96.0, 96.0), "Failed to set PNG resolution");

                WICPixelFormatGUID pixelFormat = GUID_WICPixelFormat32bppBGRA;
                CheckWic(m_frame->SetPixelFormat(&pixelFormat), "Failed to set PNG pixel format");
                if (IsEqualGUID(pixelFormat, GUID_WICPixelFormat32bppBGRA))
                {
                    m_convertTo24Bgr = false;
                }
                else if (IsEqualGUID(pixelFormat, GUID_WICPixelFormat24bppBGR))
                {
                    m_convertTo24Bgr = true;
                }
                else
                {
                    throw std::runtime_error("Unsupported WIC PNG pixel format.");
                }
            }

            void WriteRows(const uint32_t* bgraPixels, int rows)
            {
                if (rows <= 0 || !bgraPixels)
                {
                    throw std::invalid_argument("Invalid PNG scanline band.");
                }
                if (m_finished || m_writtenRows + rows > m_height)
                {
                    throw std::logic_error("PNG scanline write exceeded image height.");
                }

                if (!m_convertTo24Bgr)
                {
                    const uint64_t stride64 = static_cast<uint64_t>(m_width) * 4ULL;
                    const uint64_t bytes64 = stride64 * static_cast<uint64_t>(rows);
                    if (bytes64 > static_cast<uint64_t>(std::numeric_limits<UINT>::max()))
                    {
                        throw std::overflow_error("PNG strip buffer exceeds WIC write limit.");
                    }
                    CheckWic(
                        m_frame->WritePixels(
                            static_cast<UINT>(rows),
                            static_cast<UINT>(stride64),
                            static_cast<UINT>(bytes64),
                            const_cast<BYTE*>(reinterpret_cast<const BYTE*>(bgraPixels))),
                        "Failed writing PNG scanlines");
                }
                else
                {
                    const uint64_t stride64 = static_cast<uint64_t>(m_width) * 3ULL;
                    const uint64_t bytes64 = stride64 * static_cast<uint64_t>(rows);
                    if (bytes64 > static_cast<uint64_t>(std::numeric_limits<UINT>::max()))
                    {
                        throw std::overflow_error("PNG strip buffer exceeds WIC write limit.");
                    }
                    m_bgrScratch.resize(static_cast<size_t>(bytes64));
                    const size_t pixelCount = static_cast<size_t>(m_width) * static_cast<size_t>(rows);
                    for (size_t i = 0; i < pixelCount; ++i)
                    {
                        const uint32_t c = bgraPixels[i];
                        m_bgrScratch[i * 3 + 0] = static_cast<uint8_t>(c & 0xFFu);
                        m_bgrScratch[i * 3 + 1] = static_cast<uint8_t>((c >> 8) & 0xFFu);
                        m_bgrScratch[i * 3 + 2] = static_cast<uint8_t>((c >> 16) & 0xFFu);
                    }
                    CheckWic(
                        m_frame->WritePixels(
                            static_cast<UINT>(rows),
                            static_cast<UINT>(stride64),
                            static_cast<UINT>(bytes64),
                            m_bgrScratch.data()),
                        "Failed writing PNG scanlines");
                }

                m_writtenRows += rows;
            }

            void Finish()
            {
                if (m_finished) return;
                if (m_writtenRows != m_height)
                {
                    throw std::runtime_error("Incomplete PNG image data.");
                }
                CheckWic(m_frame->Commit(), "Failed committing PNG frame");
                CheckWic(m_encoder->Commit(), "Failed committing PNG file");
                m_frame.Reset();
                m_encoder.Reset();
                m_stream.Reset();
                m_finished = true;
            }

        private:
            // Declaration order enforces COM teardown after releasing WIC interfaces.
            ScopedComInit m_comInit;
            ComPtr<IWICImagingFactory> m_factory;
            ComPtr<IWICStream> m_stream;
            ComPtr<IWICBitmapEncoder> m_encoder;
            ComPtr<IWICBitmapFrameEncode> m_frame;
            std::vector<uint8_t> m_bgrScratch;
            int m_width{};
            int m_height{};
            int m_writtenRows{};
            bool m_convertTo24Bgr{ false };
            bool m_finished{ false };
        };
#endif
    }

    void ProgressiveImagePreviewBuilder::Reset(int fullWidth, int fullHeight, int maxPreviewWidth, int maxPreviewHeight)
    {
        if (fullWidth < 1 || fullHeight < 1 || maxPreviewWidth < 1 || maxPreviewHeight < 1)
        {
            throw std::invalid_argument("Invalid progressive preview dimensions.");
        }
        m_fullWidth = fullWidth;
        m_fullHeight = fullHeight;
        const double scale = std::min({
            1.0,
            static_cast<double>(maxPreviewWidth) / static_cast<double>(fullWidth),
            static_cast<double>(maxPreviewHeight) / static_cast<double>(fullHeight) });
        m_previewWidth = std::clamp(
            static_cast<int>(std::lround(static_cast<double>(fullWidth) * scale)),
            1,
            std::min(fullWidth, maxPreviewWidth));
        m_previewHeight = std::clamp(
            static_cast<int>(std::lround(static_cast<double>(fullHeight) * scale)),
            1,
            std::min(fullHeight, maxPreviewHeight));
        m_completedRows = 0;

        const size_t total = static_cast<size_t>(m_previewWidth) * static_cast<size_t>(m_previewHeight);
        m_sumB.assign(total, 0ULL);
        m_sumG.assign(total, 0ULL);
        m_sumR.assign(total, 0ULL);
        m_counts.assign(total, 0u);
        m_pixels.assign(total, 0u);
    }

    void ProgressiveImagePreviewBuilder::AddBand(int globalRow, int rows, const uint32_t* bgraPixels)
    {
        if (!bgraPixels || rows <= 0 || m_previewWidth <= 0 || m_previewHeight <= 0 ||
            globalRow < 0 || globalRow + rows > m_fullHeight)
        {
            return;
        }

        const int64_t fullW = m_fullWidth;
        const int64_t fullH = m_fullHeight;
        const int64_t prevW = m_previewWidth;
        const int64_t prevH = m_previewHeight;
        const int bandEnd = globalRow + rows;

        const int firstPy = std::max(0, static_cast<int>((static_cast<int64_t>(globalRow) * prevH) / fullH) - 1);
        const int lastPy = std::min(m_previewHeight - 1, static_cast<int>((static_cast<int64_t>(bandEnd - 1) * prevH) / fullH) + 1);

        #pragma omp parallel for schedule(static)
        for (int py = firstPy; py <= lastPy; ++py)
        {
            const int sy0 = static_cast<int>((static_cast<int64_t>(py) * fullH) / prevH);
            const int sy1 = std::max(sy0 + 1, static_cast<int>((static_cast<int64_t>(py + 1) * fullH) / prevH));
            const int yStart = std::max(sy0, globalRow);
            const int yEnd = std::min(sy1, bandEnd);
            if (yStart >= yEnd) continue;

            const size_t prevRowBase = static_cast<size_t>(py) * static_cast<size_t>(m_previewWidth);
            for (int px = 0; px < m_previewWidth; ++px)
            {
                const int sx0 = static_cast<int>((static_cast<int64_t>(px) * fullW) / prevW);
                const int sx1 = std::max(sx0 + 1, static_cast<int>((static_cast<int64_t>(px + 1) * fullW) / prevW));
                const size_t idx = prevRowBase + static_cast<size_t>(px);
                uint64_t b = m_sumB[idx];
                uint64_t g = m_sumG[idx];
                uint64_t r = m_sumR[idx];
                uint32_t count = m_counts[idx];

                for (int sy = yStart; sy < yEnd; ++sy)
                {
                    const uint32_t* srcRow = bgraPixels + static_cast<size_t>(sy - globalRow) * static_cast<size_t>(m_fullWidth);
                    for (int sx = sx0; sx < sx1; ++sx)
                    {
                        const uint32_t c = srcRow[sx];
                        b += static_cast<uint64_t>(c & 0xFFu);
                        g += static_cast<uint64_t>((c >> 8) & 0xFFu);
                        r += static_cast<uint64_t>((c >> 16) & 0xFFu);
                        ++count;
                    }
                }

                m_sumB[idx] = b;
                m_sumG[idx] = g;
                m_sumR[idx] = r;
                m_counts[idx] = count;
                if (count > 0)
                {
                    const uint64_t count64 = static_cast<uint64_t>(count);
                    const uint32_t outB = static_cast<uint32_t>((b + count64 / 2ULL) / count64);
                    const uint32_t outG = static_cast<uint32_t>((g + count64 / 2ULL) / count64);
                    const uint32_t outR = static_cast<uint32_t>((r + count64 / 2ULL) / count64);
                    m_pixels[idx] = 0xFF000000u | (outR << 16) | (outG << 8) | outB;
                }
            }
        }

        m_completedRows = std::max(m_completedRows, bandEnd);
    }

    ImagePreview ProgressiveImagePreviewBuilder::Snapshot() const
    {
        ImagePreview preview;
        preview.width = m_previewWidth;
        preview.height = m_previewHeight;
        preview.completedRows = m_completedRows;
        preview.totalRows = m_fullHeight;
        preview.pixels = m_pixels;
        return preview;
    }

    int ComputeStillImageBandRows(const FractalConfig& camera, bool useGpu, int requestedBandRows) noexcept
    {
        const int width = std::max(1, camera.width);
        const int height = std::max(1, camera.height);

        if (useGpu)
        {
            // Keep peak per-band VRAM buffers (subOutBuf 16B/px, activeStateBuf 20B/px) well under
            // D3D11's 128 MB safe cap even at 16K widths (15360..16384 px).
            const int maxStripByMem = std::max(
                1,
                static_cast<int>((3ULL * 1024 * 1024) / static_cast<size_t>(width)) - 2);
            const bool gpuMultiPassEligible =
                (camera.fractalType == FractalType::Mandelbrot &&
                 !camera.juliaSet &&
                 camera.zoom >= GpuPerturbationThreshold);
            const uint64_t effectiveDispatchIters = static_cast<uint64_t>(
                gpuMultiPassEligible
                    ? std::min(std::max(1, camera.maxIterations), 12288)
                    : std::max(1, camera.maxIterations));
            const uint64_t maxStripByTdr64 = 12'000'000'000ULL /
                (static_cast<uint64_t>(width) * effectiveDispatchIters);
            const int maxStripByTdr = static_cast<int>(
                std::clamp<uint64_t>(maxStripByTdr64, 16ULL, static_cast<uint64_t>(height)));

            if (requestedBandRows > 0)
            {
                return std::clamp(requestedBandRows, 1, std::min(height, maxStripByMem));
            }
            return std::min({ height, 512, maxStripByMem, maxStripByTdr });
        }

        if (requestedBandRows > 0)
        {
            return std::clamp(requestedBandRows, 1, height);
        }
        // Keep CPU band working set small (~8-16 MB) and cancellation/progress responsive at 8K/16K.
        const int autoCpuRows = static_cast<int>((1024ULL * 1024ULL) / static_cast<size_t>(width));
        return std::clamp(autoCpuRows, std::min(16, height), std::min(256, height));
    }

    bool RenderImageBands(
        const ImagePlan& plan,
        const std::function<bool(int, int, const uint32_t*)>& onBand,
        const std::atomic<bool>& cancel,
        const std::function<void(int, int)>& progress,
        int bandRows,
        MandelbrotEngine* sharedEngine)
    {
        plan.Validate();
        if (bandRows < 0)
        {
            throw std::invalid_argument("Invalid image render band size.");
        }
        if (cancel.load(std::memory_order_relaxed))
        {
            return false;
        }

        const ExecutionMode requestedMode = plan.useGpu ? ExecutionMode::Gpu : ExecutionMode::Automatic;
        std::optional<MandelbrotEngine> localEngine;
        if (!sharedEngine)
        {
            localEngine.emplace(requestedMode);
        }
        MandelbrotEngine& engine = sharedEngine ? *sharedEngine : *localEngine;
        const ExecutionMode previousMode = engine.GetExecutionMode();
        const ExecutionMode effectiveMode = (previousMode == ExecutionMode::Scalar) ? ExecutionMode::Scalar : requestedMode;
        ScopedExecutionMode modeGuard{ engine, previousMode };
        engine.SetExecutionMode(effectiveMode);

        const FractalConfig camera = plan.RenderCamera();
        const BigFloat step = BigFloat(3.0 / camera.zoom).Mul(BigFloat(1.0 / static_cast<double>(camera.width)));

        if (!sharedEngine && !camera.juliaSet && camera.zoom >= GpuPerturbationThreshold)
        {
            engine.SetMovieReferenceHint(camera.zoom, &camera.hpCenterX, &camera.hpCenterY);
        }

        HistogramCdf frameHist{};
        const HistogramCdf* histPtr = nullptr;
        if (plan.histogramEqualize)
        {
            engine.PrepareDeepReference(camera, &cancel);
            if (cancel.load(std::memory_order_relaxed)) return false;

            FractalConfig probe = camera;
            const double scale = std::min(
                1.0,
                std::min(384.0 / static_cast<double>(std::max(1, camera.width)),
                         216.0 / static_cast<double>(std::max(1, camera.height))));
            probe.width = std::max(1, static_cast<int>(std::lround(static_cast<double>(camera.width) * scale)));
            probe.height = std::max(1, static_cast<int>(std::lround(static_cast<double>(camera.height) * scale)));
            probe.renderStride = 1;
            probe.edgeRefine = false;
            std::vector<float> probeIters;
            engine.Compute(probe, probeIters, &cancel);
            if (cancel.load(std::memory_order_relaxed)) return false;
            frameHist = ColorTheme::BuildHistogramCdf(probeIters, probeIters.size(), probe.fractalType);
            histPtr = &frameHist;
        }

        int row = 0;

        if (effectiveMode == ExecutionMode::Gpu && engine.CanUseGpu(camera))
        {
            if (ScopedGpuMovieFrame gpuFrame(engine, camera.width, camera.height, false, false); gpuFrame)
            {
                const int gpuBandRows = ComputeStillImageBandRows(camera, true, bandRows);
                std::vector<uint32_t> gpuBandPixels;

                engine.PrepareDeepReference(camera, &cancel);
                if (cancel.load(std::memory_order_relaxed)) return false;

                bool gpuOk = true;
                while (row < camera.height && gpuOk)
                {
                    if (cancel.load(std::memory_order_relaxed)) return false;
                    const int rows = std::min(gpuBandRows, camera.height - row);
                    const int topHalo = (row > 0) ? 1 : 0;
                    const int bottomHalo = (row + rows < camera.height) ? 1 : 0;
                    const int firstRow = row - topHalo;
                    const int bandHeight = rows + topHalo + bottomHalo;
                    const BigFloat rowOffset((camera.height - bandHeight) * 0.5 - firstRow);

                    FractalConfig band = camera;
                    band.height = bandHeight;
                    band.SetCenter(camera.hpCenterX, camera.hpCenterY + step.Mul(rowOffset));

                    gpuBandPixels.resize(static_cast<size_t>(camera.width) * static_cast<size_t>(rows));
                    gpuOk = engine.RenderGpuMovieBand(
                        band, topHalo, rows, row,
                        plan.theme, plan.frequency, plan.phase, plan.invert, plan.interior,
                        gpuBandPixels.data(), &cancel, false, nullptr, &plan.lighting, histPtr);
                    if (cancel.load(std::memory_order_relaxed)) return false;

                    if (gpuOk)
                    {
                        if (onBand && !onBand(row, rows, gpuBandPixels.data()))
                        {
                            return false;
                        }
                        row += rows;
                        if (progress)
                        {
                            progress(row, camera.height);
                        }
                    }
                }

                if (cancel.load(std::memory_order_relaxed)) return false;
                if (gpuOk && row == camera.height)
                {
                    return gpuFrame.Finish(camera.width, camera.height, nullptr, nullptr);
                }
            }
        }

        if (row >= camera.height)
        {
            return true;
        }

        // CPU rendering path (or seamless mid-image fallback if GPU band failed).
        if (engine.GetExecutionMode() == ExecutionMode::Gpu)
        {
            engine.SetExecutionMode(ExecutionMode::Automatic);
        }

        engine.PrepareDeepReference(camera, &cancel);
        if (cancel.load(std::memory_order_relaxed)) return false;

        const int cpuBandRows = ComputeStillImageBandRows(camera, false, bandRows);
        std::vector<float> iterations;
        std::vector<SubpixelSamples> subpixels;
        std::vector<uint32_t> painted;

        while (row < camera.height)
        {
            if (cancel.load(std::memory_order_relaxed)) return false;
            const int rows = std::min(cpuBandRows, camera.height - row);
            const int topHalo = (row > 0) ? 1 : 0;
            const int bottomHalo = (row + rows < camera.height) ? 1 : 0;
            const int firstRow = row - topHalo;
            const int bandHeight = rows + topHalo + bottomHalo;
            const size_t bandCount = static_cast<size_t>(camera.width) * static_cast<size_t>(bandHeight);
            painted.resize(bandCount);
            const BigFloat rowOffset((camera.height - bandHeight) * 0.5 - firstRow);

            FractalConfig band = camera;
            band.height = bandHeight;
            band.SetCenter(camera.hpCenterX, camera.hpCenterY + step.Mul(rowOffset));
            engine.Compute(band, iterations, &cancel, &subpixels);
            if (cancel.load(std::memory_order_relaxed)) return false;

            // Halo rows preserve complete 3x3 neighborhoods across band boundaries for
            // subpixel refinement and 3D directional relief normals.
            plan.theme.Recolor(
                iterations, painted.data(), bandCount,
                plan.frequency, plan.phase, plan.invert, plan.interior,
                band.fractalType, band.width, &subpixels, false,
                &plan.lighting, plan.histogramEqualize, histPtr);

            const uint32_t* visiblePixels = painted.data() + static_cast<size_t>(topHalo) * static_cast<size_t>(camera.width);
            if (onBand && !onBand(row, rows, visiblePixels))
            {
                return false;
            }
            row += rows;
            if (progress)
            {
                progress(row, camera.height);
            }
        }

        return true;
    }

    std::vector<uint32_t> RenderStillImage(
        const ImagePlan& plan,
        const std::atomic<bool>& cancel,
        const std::function<void(float)>& progress,
        int bandRows,
        MandelbrotEngine* sharedEngine)
    {
        plan.Validate();
        const size_t totalPixels = static_cast<size_t>(plan.width) * static_cast<size_t>(plan.height);
        std::vector<uint32_t> output(totalPixels);

        const bool completed = RenderImageBands(
            plan,
            [&](int globalRow, int rows, const uint32_t* pixels) -> bool
            {
                const size_t dstOffset = static_cast<size_t>(globalRow) * static_cast<size_t>(plan.width);
                const size_t count = static_cast<size_t>(rows) * static_cast<size_t>(plan.width);
                std::memcpy(output.data() + dstOffset, pixels, count * sizeof(uint32_t));
                return true;
            },
            cancel,
            [&](int doneRows, int totalRows)
            {
                if (progress && totalRows > 0)
                {
                    progress(static_cast<float>(static_cast<double>(doneRows) / static_cast<double>(totalRows)));
                }
            },
            bandRows,
            sharedEngine);

        if (!completed)
        {
            return {};
        }
        return output;
    }

    void WritePngFile(
        const std::wstring& destination,
        int width,
        int height,
        const uint32_t* bgraPixels)
    {
        if (destination.empty() || !bgraPixels || width < 1 || height < 1 ||
            width > MaxStillImageDimension || height > MaxStillImageDimension ||
            static_cast<uint64_t>(width) * static_cast<uint64_t>(height) > MaxStillImagePixels)
        {
            throw std::invalid_argument("Invalid PNG output path, dimensions, or pixel buffer.");
        }

#ifdef _WIN32
        std::wstring staging = CreateUniqueStagingFile(destination);
        const std::wstring destWin32 = ToExtendedWin32Path(destination);
        try
        {
            {
                StreamingPngWriter writer(staging, width, height);
                const int stripRows = std::clamp(
                    static_cast<int>((4ULL * 1024 * 1024) / static_cast<size_t>(width)),
                    1, height);
                for (int row = 0; row < height; row += stripRows)
                {
                    const int rows = std::min(stripRows, height - row);
                    writer.WriteRows(bgraPixels + static_cast<size_t>(row) * static_cast<size_t>(width), rows);
                }
                writer.Finish();
            }
            if (!MoveFileExW(staging.c_str(), destWin32.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            {
                throw std::system_error(GetLastError(), std::system_category(), "Cannot save PNG image");
            }
            staging.clear();
        }
        catch (...)
        {
            if (!staging.empty())
            {
                DeleteFileW(staging.c_str());
            }
            throw;
        }
#else
        throw std::runtime_error("WIC PNG export is only supported on Windows.");
#endif
    }

    ImageExporter::ImageExporter(ImagePlan plan, std::wstring destination)
        : m_totalRows(plan.height)
        , m_startTime(std::chrono::steady_clock::now())
    {
        if (destination.empty())
        {
            throw std::invalid_argument("Image export destination path is empty.");
        }
        plan.Validate();
        m_worker = std::thread([this, plan = std::move(plan), destination = std::move(destination)]() mutable
        {
            Run(std::move(plan), std::move(destination));
        });
    }

    ImageExporter::~ImageExporter()
    {
        Stop();
    }

    void ImageExporter::Cancel()
    {
        m_cancel.store(true, std::memory_order_release);
    }

    void ImageExporter::Stop()
    {
        Cancel();
        if (m_worker.joinable())
        {
            m_worker.join();
        }
    }

    ImageProgress ImageExporter::Progress() const
    {
        std::lock_guard lock(m_mutex);
        const auto end = m_finished ? m_endTime : std::chrono::steady_clock::now();
        const double elapsed = std::max(0.0, std::chrono::duration<double>(end - m_startTime).count());
        return {
            m_completedRows.load(std::memory_order_relaxed),
            m_totalRows,
            m_finished,
            m_canceled,
            m_finalizing.load(std::memory_order_relaxed),
            m_error,
            elapsed
        };
    }

    std::optional<ImagePreview> ImageExporter::TakePreview()
    {
        std::lock_guard lock(m_mutex);
        auto result = std::move(m_preview);
        m_preview.reset();
        return result;
    }

    void ImageExporter::Run(ImagePlan plan, std::wstring destination)
    {
#ifdef _WIN32
        std::wstring staging;
        bool ownsStaging = false;
        try
        {
            ThrowIfCanceled(m_cancel);
            staging = CreateUniqueStagingFile(destination);
            const std::wstring destWin32 = ToExtendedWin32Path(destination);
            ownsStaging = true;

            ProgressiveImagePreviewBuilder previewBuilder;
            previewBuilder.Reset(plan.width, plan.height);
            auto lastPreviewUpdate = std::chrono::steady_clock::now() - std::chrono::seconds(1);

            {
                StreamingPngWriter writer(staging, plan.width, plan.height);

                const bool completed = RenderImageBands(
                    plan,
                    [&](int globalRow, int rows, const uint32_t* pixels) -> bool
                    {
                        if (m_cancel.load(std::memory_order_relaxed))
                        {
                            return false;
                        }
                        writer.WriteRows(pixels, rows);
                        const int doneRows = globalRow + rows;
                        m_completedRows.store(doneRows, std::memory_order_relaxed);

                        previewBuilder.AddBand(globalRow, rows, pixels);
                        const auto now = std::chrono::steady_clock::now();
                        if (globalRow == 0 || doneRows >= plan.height ||
                            now - lastPreviewUpdate >= std::chrono::milliseconds(250))
                        {
                            auto snapshot = previewBuilder.Snapshot();
                            {
                                std::lock_guard lock(m_mutex);
                                m_preview = std::move(snapshot);
                            }
                            lastPreviewUpdate = now;
                        }
                        return !m_cancel.load(std::memory_order_relaxed);
                    },
                    m_cancel);

                if (!completed || m_cancel.load(std::memory_order_relaxed))
                {
                    throw Canceled{};
                }

                m_finalizing.store(true, std::memory_order_relaxed);
                writer.Finish();
            }

            ThrowIfCanceled(m_cancel);
            if (!MoveFileExW(staging.c_str(), destWin32.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            {
                throw std::system_error(GetLastError(), std::system_category(), "Cannot save completed PNG image");
            }
            staging.clear();
        }
        catch (const Canceled&)
        {
            std::lock_guard lock(m_mutex);
            m_canceled = true;
        }
        catch (const std::exception& error)
        {
            std::lock_guard lock(m_mutex);
            m_error = ExceptionMessageToWide(error);
        }
        catch (...)
        {
            std::lock_guard lock(m_mutex);
            m_error = L"Unexpected image export error.";
        }

        if (ownsStaging && !staging.empty())
        {
            DeleteFileW(staging.c_str());
        }
        m_finalizing.store(false, std::memory_order_relaxed);
        std::lock_guard lock(m_mutex);
        m_endTime = std::chrono::steady_clock::now();
        m_finished = true;
#else
        (void)plan;
        (void)destination;
        std::lock_guard lock(m_mutex);
        m_error = L"WIC PNG export is only supported on Windows.";
        m_endTime = std::chrono::steady_clock::now();
        m_finished = true;
#endif
    }
}
