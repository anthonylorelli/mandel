#include "pch.h"
#include "TestHarness.h"
#include "ImageExport.h"
#include "BandRenderer.h"
#include "MovieCli.h"
#include "PngMetadata.h"
#include "ExportPathUtils.h"
#include "ViewState.h"
#include "ViewStateJson.h"

#include <atomic>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <thread>
#include <vector>
#include <wincodec.h>
#include <wrl/client.h>

#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "ole32.lib")

using namespace Fractal;
using Microsoft::WRL::ComPtr;

namespace
{
    struct TempFile
    {
        std::filesystem::path path;
        explicit TempFile(const wchar_t* ext)
        {
            static std::atomic<uint64_t> seq{};
            path = std::filesystem::temp_directory_path() /
                (L"fractal-img-test-" + std::to_wstring(GetCurrentProcessId()) +
                 L"-" + std::to_wstring(GetTickCount64()) +
                 L"-" + std::to_wstring(++seq) + ext);
        }
        ~TempFile()
        {
            std::error_code ignored;
            std::filesystem::remove(path, ignored);
        }
    };

    std::string ReadBytes(const std::filesystem::path& path)
    {
        std::ifstream in(path, std::ios::binary);
        return { std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>() };
    }

    std::string WideToUtf8Ascii(const std::wstring& w)
    {
        std::string s;
        s.reserve(w.size());
        for (wchar_t c : w) s.push_back(static_cast<char>(c));
        return s;
    }

    std::vector<uint32_t> DecodePngWic(const std::filesystem::path& path, int& outWidth, int& outHeight)
    {
        struct ComGuard
        {
            HRESULT hr{ CoInitializeEx(nullptr, COINIT_MULTITHREADED) };
            ~ComGuard() { if (SUCCEEDED(hr)) CoUninitialize(); }
        } com;
        ASSERT_TRUE(SUCCEEDED(com.hr) || com.hr == RPC_E_CHANGED_MODE);

        ComPtr<IWICImagingFactory> factory;
        ASSERT_EQ(S_OK, CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)));

        ComPtr<IWICBitmapDecoder> decoder;
        ASSERT_EQ(S_OK, factory->CreateDecoderFromFilename(
            path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder));

        ComPtr<IWICBitmapFrameDecode> frame;
        ASSERT_EQ(S_OK, decoder->GetFrame(0, &frame));

        UINT w = 0, h = 0;
        ASSERT_EQ(S_OK, frame->GetSize(&w, &h));
        outWidth = static_cast<int>(w);
        outHeight = static_cast<int>(h);

        ComPtr<IWICFormatConverter> converter;
        ASSERT_EQ(S_OK, factory->CreateFormatConverter(&converter));
        ASSERT_EQ(S_OK, converter->Initialize(
            frame.Get(),
            GUID_WICPixelFormat32bppBGRA,
            WICBitmapDitherTypeNone,
            nullptr,
            0.0,
            WICBitmapPaletteTypeCustom));

        std::vector<uint32_t> pixels(static_cast<size_t>(w) * static_cast<size_t>(h));
        ASSERT_EQ(S_OK, converter->CopyPixels(
            nullptr,
            w * 4u,
            static_cast<UINT>(pixels.size() * sizeof(uint32_t)),
            reinterpret_cast<BYTE*>(pixels.data())));
        return pixels;
    }

    bool WaitForExporter(ImageExporter& exporter, int timeoutSeconds = 30)
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(timeoutSeconds);
        while (std::chrono::steady_clock::now() < deadline)
        {
            if (exporter.Progress().finished) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
        }
        return exporter.Progress().finished;
    }

    int MaxChannelDiff(uint32_t a, uint32_t b)
    {
        int diff = 0;
        for (int shift = 0; shift < 32; shift += 8)
        {
            const int ca = static_cast<int>((a >> shift) & 0xFFu);
            const int cb = static_cast<int>((b >> shift) & 0xFFu);
            diff = std::max(diff, std::abs(ca - cb));
        }
        return diff;
    }

    double FilteredPixelError(
        const std::vector<uint32_t>& a,
        const std::vector<uint32_t>& b,
        int width,
        int height)
    {
        double squared = 0.0;
        for (int y = 1; y < height - 1; ++y)
        {
            for (int x = 1; x < width - 1; ++x)
            {
                for (int shift : { 0, 8, 16 })
                {
                    double delta = 0.0;
                    for (int dy = -1; dy <= 1; ++dy)
                    {
                        for (int dx = -1; dx <= 1; ++dx)
                        {
                            const size_t i = static_cast<size_t>(y + dy) * static_cast<size_t>(width) + static_cast<size_t>(x + dx);
                            delta += static_cast<int>((a[i] >> shift) & 255) - static_cast<int>((b[i] >> shift) & 255);
                        }
                    }
                    squared += (delta * delta) / 81.0;
                }
            }
        }
        return std::sqrt(squared / ((width - 2.0) * (height - 2.0) * 3.0));
    }
}

TEST_CASE(ImageExport, ValidatesResolutionPresets16KAndRejectsInvalidPlans)
{
    ASSERT_EQ(6u, ImageResolutions.size());
    bool has4k = false, has8k = false, has16k = false;
    for (const auto& preset : ImageResolutions)
    {
        ImagePlan plan;
        plan.width = preset.width;
        plan.height = preset.height;
        plan.Validate();
        if (preset.width == 3840 && preset.height == 2160) has4k = true;
        if (preset.width == 7680 && preset.height == 4320) has8k = true;
        if (preset.width == 15360 && preset.height == 8640) has16k = true;
    }
    ASSERT_TRUE(has4k);
    ASSERT_TRUE(has8k);
    ASSERT_TRUE(has16k);

    // Portrait 16K, True 16K, and 12K square are within limits.
    for (const auto [w, h] : std::array<std::pair<int, int>, 3>{{ { 8640, 15360 }, { 16384, 9216 }, { 12000, 12000 } }})
    {
        ImagePlan p;
        p.width = w;
        p.height = h;
        p.Validate();
    }

    auto expectInvalid = [](const ImagePlan& bad)
    {
        bool threw = false;
        try { bad.Validate(); }
        catch (const std::invalid_argument&) { threw = true; }
        ASSERT_TRUE(threw);
    };

    { ImagePlan p; p.width = 0; expectInvalid(p); }
    { ImagePlan p; p.height = -1; expectInvalid(p); }
    { ImagePlan p; p.width = MaxStillImageDimension + 1; p.height = 100; expectInvalid(p); }
    { ImagePlan p; p.width = 16384; p.height = 16384; expectInvalid(p); } // exceeds 151 MP cap
    { ImagePlan p; p.view.maxIterations = 0; expectInvalid(p); }
    { ImagePlan p; p.view.zoom = 0.01; expectInvalid(p); }
    { ImagePlan p; p.palette.frequency = 0.0f; expectInvalid(p); }
    { ImagePlan p; p.palette.lighting.elevationDeg = 90.0f; expectInvalid(p); }
    { ImagePlan p; p.palette.lighting.strength = 3.0f; expectInvalid(p); }
    {
        ImagePlan p;
        p.view.fractalType = FractalType::Newton;
        p.view.juliaSet = true;
        expectInvalid(p);
    }

    // Verify band row budgeting stays bounded for 4K, 8K, and 16K widths on GPU and CPU.
    for (const auto [w, h] : std::array<std::pair<int, int>, 3>{{ { 3840, 2160 }, { 7680, 4320 }, { 15360, 8640 } }})
    {
        FractalConfig cam;
        cam.width = w;
        cam.height = h;
        cam.maxIterations = 2000;
        const int gpuRows = ComputeStillImageBandRows(cam, true);
        const int cpuRows = ComputeStillImageBandRows(cam, false);
        ASSERT_TRUE(gpuRows >= 1 && gpuRows <= h);
        ASSERT_TRUE(cpuRows >= 1 && cpuRows <= h);
        // Active-state buffer (20 bytes/px) must remain well under D3D11's 128 MB buffer limit.
        const uint64_t gpuBandPixels = static_cast<uint64_t>(w) * static_cast<uint64_t>(gpuRows + 2);
        ASSERT_TRUE(gpuBandPixels * 20ULL <= 128ULL * 1024 * 1024);
    }
}

TEST_CASE(ImageExport, BandedRenderingMatchesFullFrameWithoutSeamsAcrossEffects)
{
    std::atomic<bool> cancel{ false };

    auto assertPixelsWithin1 = [](const std::vector<uint32_t>& a, const std::vector<uint32_t>& b)
    {
        ASSERT_EQ(a.size(), b.size());
        for (size_t i = 0; i < a.size(); ++i)
        {
            ASSERT_LE(MaxChannelDiff(a[i], b[i]), 1);
        }
    };

    // 1. Overview with 3D directional lighting + histogram equalization:
    //    deterministic repeatability and <= 1 LSB agreement across arbitrary band splits.
    ImagePlan overview;
    overview.width = 160;
    overview.height = 100;
    overview.view.fractalType = FractalType::Mandelbrot;
    overview.view.SetCenter(-0.75, 0.0);
    overview.view.zoom = 1.25;
    overview.view.maxIterations = 300;
    overview.view.smooth = true;
    overview.palette.theme.SetPreset(PresetTheme::Inferno);
    overview.palette.lighting.enabled = true;
    overview.palette.lighting.azimuthDeg = 135.0f;
    overview.palette.lighting.elevationDeg = 42.0f;
    overview.palette.lighting.strength = 1.25f;
    overview.palette.histogramEqualize = true;
    overview.useGpu = false;

    const auto ovFull = RenderStillImage(overview, cancel, {}, 100);
    const auto ovBanded13 = RenderStillImage(overview, cancel, {}, 13);
    const auto ovBanded29 = RenderStillImage(overview, cancel, {}, 29);

    ASSERT_EQ(static_cast<size_t>(160 * 100), ovFull.size());
    ASSERT_TRUE(ovBanded13 == RenderStillImage(overview, cancel, {}, 13));
    assertPixelsWithin1(ovFull, ovBanded13);
    assertPixelsWithin1(ovFull, ovBanded29);

    // Confirm non-flat fractal image with distinct colors.
    std::set<uint32_t> uniqueColors(ovFull.begin(), ovFull.end());
    ASSERT_TRUE(uniqueColors.size() > 32);

    // 2. Chaotic Seahorse Valley with histogram + 3D directional lighting:
    //    >99.8% pixels agree within 1 LSB (only isolated 1-ULP boundary-escape pixels can differ).
    ImagePlan seahorse;
    seahorse.width = 160;
    seahorse.height = 100;
    seahorse.view.fractalType = FractalType::Mandelbrot;
    seahorse.view.SetCenter(-0.743643887, 0.131825904);
    seahorse.view.zoom = 120.0;
    seahorse.view.maxIterations = 400;
    seahorse.view.smooth = true;
    seahorse.palette.theme.SetPreset(PresetTheme::Inferno);
    seahorse.palette.lighting.enabled = true;
    seahorse.palette.lighting.strength = 1.25f;
    seahorse.palette.histogramEqualize = true;
    seahorse.useGpu = false;

    const auto shFull = RenderStillImage(seahorse, cancel, {}, 100);
    const auto shBanded13 = RenderStillImage(seahorse, cancel, {}, 13);
    size_t closePixels = 0;
    for (size_t i = 0; i < shFull.size(); ++i)
    {
        if (MaxChannelDiff(shFull[i], shBanded13[i]) <= 1) ++closePixels;
    }
    ASSERT_TRUE(static_cast<double>(closePixels) / static_cast<double>(shFull.size()) > 0.998);

    // 3. Orbit Trap coloring + Julia set across arbitrary band splits.
    ImagePlan juliaPlan;
    juliaPlan.width = 128;
    juliaPlan.height = 80;
    juliaPlan.view.fractalType = FractalType::Mandelbrot;
    juliaPlan.view.juliaSet = true;
    juliaPlan.view.juliaX = BigFloat(-0.8);
    juliaPlan.view.juliaY = BigFloat(0.156);
    juliaPlan.view.SetCenter(0.0, 0.0);
    juliaPlan.view.zoom = 1.0;
    juliaPlan.view.maxIterations = 300;
    juliaPlan.view.coloringMode = ColoringMode::OrbitTrapCross;
    juliaPlan.palette.theme.SetPreset(PresetTheme::Cyberpunk);
    juliaPlan.useGpu = false;

    const auto juliaFull = RenderStillImage(juliaPlan, cancel, {}, 80);
    const auto juliaBanded = RenderStillImage(juliaPlan, cancel, {}, 17);
    assertPixelsWithin1(juliaFull, juliaBanded);

    // 4. Deep zoom perturbation (> 1e11) across bands.
    ImagePlan deepPlan;
    deepPlan.width = 96;
    deepPlan.height = 64;
    deepPlan.view.fractalType = FractalType::Mandelbrot;
    BigFloat dx, dy;
    ASSERT_TRUE(BigFloat::TryParse("-0.743643887037158704752191506114774", dx));
    ASSERT_TRUE(BigFloat::TryParse("0.131825904205311970493132056385139", dy));
    deepPlan.view.SetCenter(dx, dy);
    deepPlan.view.zoom = 1e14;
    deepPlan.view.maxIterations = 1200;
    deepPlan.palette.theme.SetPreset(PresetTheme::ElectricBlue);
    deepPlan.useGpu = false;

    const auto deepFull = RenderStillImage(deepPlan, cancel, {}, 64);
    const auto deepBanded = RenderStillImage(deepPlan, cancel, {}, 19);
    assertPixelsWithin1(deepFull, deepBanded);
}

TEST_CASE(ImageExport, GpuStreamingStillImageMatchesCpuAndSupports16KWidthStride)
{
    FractalEngine sharedGpu(ExecutionMode::Gpu, true);
    if (!sharedGpu.IsGpuAvailable())
    {
        return;
    }

    std::atomic<bool> cancel{ false };
    ImagePlan plan;
    plan.width = 192;
    plan.height = 108;
    plan.view.fractalType = FractalType::Mandelbrot;
    plan.view.SetCenter(-0.743643887, 0.131825904);
    plan.view.zoom = 80.0;
    plan.view.maxIterations = 300;
    plan.palette.theme.SetPreset(PresetTheme::TwilightOcean);
    plan.palette.lighting.enabled = true;
    plan.palette.lighting.strength = 1.0f;

    plan.useGpu = false;
    const auto cpuPixels = RenderStillImage(plan, cancel, {}, 32);

    plan.useGpu = true;
    const auto gpuWhole = RenderStillImage(plan, cancel, {}, plan.height, &sharedGpu);
    ASSERT_FALSE(sharedGpu.LastGpuMovieFrameUsedFullAccum());
    const auto gpuPixels = RenderStillImage(plan, cancel, {}, 32, &sharedGpu);
    ASSERT_FALSE(sharedGpu.LastGpuMovieFrameUsedFullAccum());

    ASSERT_EQ(cpuPixels.size(), gpuWhole.size());
    ASSERT_EQ(cpuPixels.size(), gpuPixels.size());
    // Halo rows guarantee zero band seams on GPU strip readback with 3x3 Sobel 3D lighting.
    for (size_t i = 0; i < gpuWhole.size(); ++i)
    {
        ASSERT_LE(MaxChannelDiff(gpuWhole[i], gpuPixels[i]), 1);
    }
    // Filtered 3x3 RMSE matches GpuTests.cpp parity threshold (tolerating fp32-vs-fp64 filament shifts).
    ASSERT_LT(FilteredPixelError(cpuPixels, gpuPixels, plan.width, plan.height), 5.0);

    // Exercise a genuine 16K-wide strip (15360 x 16) through GPU strip readback AND WIC PNG
    // to verify 16K stride coordinate tables, bounded VRAM buffers, and WIC WritePixels.
    ImagePlan wide16k;
    wide16k.width = 15360;
    wide16k.height = 16;
    wide16k.view.fractalType = FractalType::Mandelbrot;
    wide16k.view.SetCenter(-0.75, 0.0);
    wide16k.view.zoom = 1.0;
    wide16k.view.maxIterations = 80;
    wide16k.useGpu = true;

    int gpuWideRows = 0;
    const bool gpuWideOk = RenderImageBands(
        wide16k,
        [&](int globalRow, int rows, const uint32_t*)
        {
            ASSERT_EQ(gpuWideRows, globalRow);
            gpuWideRows += rows;
            return true;
        },
        cancel, {}, 8, &sharedGpu);
    ASSERT_TRUE(gpuWideOk);
    ASSERT_EQ(16, gpuWideRows);
    ASSERT_FALSE(sharedGpu.LastGpuMovieFrameUsedFullAccum());

    TempFile widePng(L".png");
    ImageExporter exporter(wide16k, widePng.path.wstring());
    ASSERT_TRUE(WaitForExporter(exporter, 30));
    const auto prog = exporter.Progress();
    ASSERT_TRUE(prog.error.empty());
    ASSERT_FALSE(prog.canceled);
    ASSERT_EQ(16, prog.completedRows);

    int decW = 0, decH = 0;
    const auto decoded = DecodePngWic(widePng.path, decW, decH);
    ASSERT_EQ(15360, decW);
    ASSERT_EQ(16, decH);
    ASSERT_EQ(static_cast<size_t>(15360 * 16), decoded.size());
}

TEST_CASE(ImageExport, ProgressivePreviewBuilderPreservesAspectAndAveragesAccurately)
{
    // 16K landscape -> 960 x 540
    ProgressiveImagePreviewBuilder landscape;
    landscape.Reset(15360, 8640);
    ASSERT_EQ(960, landscape.PreviewWidth());
    ASSERT_EQ(540, landscape.PreviewHeight());

    // 16K portrait -> bounded by maxPreviewHeight = 540
    ProgressiveImagePreviewBuilder portrait;
    portrait.Reset(8640, 15360);
    ASSERT_EQ(304, portrait.PreviewWidth());
    ASSERT_EQ(540, portrait.PreviewHeight());

    // Exact box-average verification across split bands on a 4x4 -> 2x2 synthetic gradient.
    ProgressiveImagePreviewBuilder tinyPreview;
    tinyPreview.Reset(4, 4, 2, 2);
    ASSERT_EQ(2, tinyPreview.PreviewWidth());
    ASSERT_EQ(2, tinyPreview.PreviewHeight());

    const uint32_t topBand[8]{
        0xFF102030u, 0xFF304050u, 0xFF000000u, 0xFF000000u,
        0xFF506070u, 0xFF708090u, 0xFF000000u, 0xFF000000u
    };
    const uint32_t botBand[8]{
        0xFFFFFFFFu, 0xFFFFFFFFu, 0xFF204060u, 0xFF406080u,
        0xFFFFFFFFu, 0xFFFFFFFFu, 0xFF6080A0u, 0xFF80A0C0u
    };

    tinyPreview.AddBand(0, 2, topBand);
    const auto midSnap = tinyPreview.Snapshot();
    ASSERT_EQ(2, midSnap.completedRows);
    ASSERT_EQ(4, midSnap.totalRows);
    ASSERT_EQ(0xFF405060u, midSnap.pixels[0]); // avg of (10,30,50,70)=40, (20,40,60,80)=50, (30,50,70,90)=60
    ASSERT_EQ(0xFF000000u, midSnap.pixels[1]);
    ASSERT_EQ(0x00000000u, midSnap.pixels[2]); // unrendered row stays transparent

    tinyPreview.AddBand(2, 2, botBand);
    const auto endSnap = tinyPreview.Snapshot();
    ASSERT_EQ(4, endSnap.completedRows);
    ASSERT_EQ(0xFFFFFFFFu, endSnap.pixels[2]);
    ASSERT_EQ(0xFF507090u, endSnap.pixels[3]);

    // Split a single preview row across two distinct 1-row bands to verify cross-band RGB accumulation.
    ProgressiveImagePreviewBuilder splitRowPreview;
    splitRowPreview.Reset(4, 4, 2, 2);
    splitRowPreview.AddBand(0, 1, topBand);     // row 0 only (half of preview row 0)
    splitRowPreview.AddBand(1, 1, topBand + 4); // row 1 completes preview row 0
    const auto splitSnap = splitRowPreview.Snapshot();
    ASSERT_EQ(2, splitSnap.completedRows);
    ASSERT_EQ(0xFF405060u, splitSnap.pixels[0]);
    ASSERT_EQ(0xFF000000u, splitSnap.pixels[1]);

    // 64-bit RGB accumulation must not overflow uint32_t even on a 1x1 thumbnail of >18M bright pixels
    // (15360 * 1200 * 0xFE = 4,681,728,000 > UINT32_MAX).
    ProgressiveImagePreviewBuilder singleBin;
    singleBin.Reset(15360, 1200, 1, 1);
    ASSERT_EQ(1, singleBin.PreviewWidth());
    ASSERT_EQ(1, singleBin.PreviewHeight());
    const std::vector<uint32_t> brightRow(15360, 0xFFFEEEDDu);
    for (int row = 0; row < 1200; ++row)
    {
        singleBin.AddBand(row, 1, brightRow.data());
    }
    const auto overflowSnap = singleBin.Snapshot();
    ASSERT_EQ(1200, overflowSnap.completedRows);
    ASSERT_EQ(1u, overflowSnap.pixels.size());
    ASSERT_EQ(0xFFFEEEDDu, overflowSnap.pixels[0]);
}

TEST_CASE(ImageExport, StreamingPngExporterWritesExactLosslessPngAndCancelPreservesFile)
{
    std::atomic<bool> cancel{ false };
    ImagePlan plan;
    plan.width = 160;
    plan.height = 96;
    plan.view.fractalType = FractalType::BurningShip;
    plan.view.SetCenter(-1.75, 0.03);
    plan.view.zoom = 35.0;
    plan.view.maxIterations = 250;
    plan.palette.theme.SetPreset(PresetTheme::Inferno);
    plan.useGpu = false;

    const auto expected = RenderStillImage(plan, cancel);

    TempFile pngFile(L".png");
    {
        ImageExporter exporter(plan, pngFile.path.wstring());
        ASSERT_TRUE(WaitForExporter(exporter, 30));
        const auto prog = exporter.Progress();
        ASSERT_TRUE(prog.error.empty());
        ASSERT_FALSE(prog.canceled);
        ASSERT_EQ(96, prog.completedRows);
        ASSERT_EQ(96, prog.totalRows);
        auto preview = exporter.TakePreview();
        ASSERT_TRUE(preview.has_value());
        ASSERT_EQ(160, preview->width);
        ASSERT_EQ(96, preview->height);
    }

    // Verify valid PNG signature and exact pixel match after WIC decode.
    const std::string rawBytes = ReadBytes(pngFile.path);
    ASSERT_TRUE(rawBytes.size() > 16);
    ASSERT_EQ(static_cast<unsigned char>(0x89), static_cast<unsigned char>(rawBytes[0]));
    ASSERT_EQ('P', rawBytes[1]);
    ASSERT_EQ('N', rawBytes[2]);
    ASSERT_EQ('G', rawBytes[3]);

    int decW = 0, decH = 0;
    const auto decoded = DecodePngWic(pngFile.path, decW, decH);
    ASSERT_EQ(160, decW);
    ASSERT_EQ(96, decH);
    ASSERT_TRUE(decoded == expected);

    // Verify WritePngFile helper produces identical lossless PNG.
    TempFile directPng(L".png");
    WritePngFile(directPng.path.wstring(), 160, 96, expected.data());
    int dirW = 0, dirH = 0;
    const auto dirDecoded = DecodePngWic(directPng.path, dirW, dirH);
    ASSERT_EQ(160, dirW);
    ASSERT_EQ(96, dirH);
    ASSERT_TRUE(dirDecoded == expected);

    // Verify mid-render cancellation preserves an existing file and leaves zero .fractal-*.tmp staging files behind.
    static std::atomic<uint64_t> cancelDirSeq{};
    const auto cancelDir = std::filesystem::temp_directory_path() /
        (L"fractal-cancel-dir-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(++cancelDirSeq));
    std::filesystem::create_directories(cancelDir);
    struct DirCleanup
    {
        std::filesystem::path dir;
        ~DirCleanup() { std::error_code ec; std::filesystem::remove_all(dir, ec); }
    } cleanup{ cancelDir };

    const auto existingPath = cancelDir / L"existing.png";
    const std::string sentinel = "existing-png-sentinel";
    {
        std::ofstream f(existingPath, std::ios::binary);
        f.write(sentinel.data(), static_cast<std::streamsize>(sentinel.size()));
    }
    ImagePlan slowPlan = plan;
    slowPlan.width = 1920;
    slowPlan.height = 1080;
    slowPlan.view.maxIterations = 4000;
    {
        ImageExporter exporter(slowPlan, existingPath.wstring());
        // Wait briefly for the worker to start staging/rendering before canceling so staging cleanup is exercised.
        const auto waitStart = std::chrono::steady_clock::now() + std::chrono::milliseconds(250);
        while (std::chrono::steady_clock::now() < waitStart)
        {
            const auto p = exporter.Progress();
            if (p.completedRows > 0 || p.finished) break;
            bool sawTmp = false;
            std::error_code ec;
            for (const auto& entry : std::filesystem::directory_iterator(cancelDir, ec))
            {
                if (entry.path().extension() == L".tmp") { sawTmp = true; break; }
            }
            if (sawTmp) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        exporter.Cancel();
        ASSERT_TRUE(WaitForExporter(exporter, 30));
        const auto prog = exporter.Progress();
        ASSERT_TRUE(prog.canceled);
        ASSERT_TRUE(prog.error.empty());
    }
    ASSERT_TRUE(ReadBytes(existingPath) == sentinel);
    int remainingTmpFiles = 0;
    for (const auto& entry : std::filesystem::directory_iterator(cancelDir))
    {
        if (entry.path().extension() == L".tmp") ++remainingTmpFiles;
    }
    ASSERT_EQ(0, remainingTmpFiles);
}

TEST_CASE(ImageExport, CliParsesExportImagePresetsConfigAndRejectsConflicts)
{
    // Usage documents --export-image and 16k.
    const std::wstring usage = MovieCliUsage();
    ASSERT_TRUE(usage.find(L"--export-image") != std::wstring::npos);
    ASSERT_TRUE(usage.find(L"16k") != std::wstring::npos);

    // Minimal --export-image defaults to 4K UHD (3840x2160).
    const auto minimal = ParseMovieCli({ L"--export-image", L"shot.png" });
    ASSERT_TRUE(minimal.action == CliAction::ExportImage);
    ASSERT_TRUE(minimal.imageOptions.outputPath == L"shot.png");
    ASSERT_EQ(3840, minimal.imageOptions.plan.width);
    ASSERT_EQ(2160, minimal.imageOptions.plan.height);
    ASSERT_TRUE(minimal.imageOptions.plan.useGpu);

    // Inline =path, -o path, and /? help.
    const auto inlinePath = ParseMovieCli({ L"--export-image=inline.png", L"--resolution", L"8k" });
    ASSERT_TRUE(inlinePath.action == CliAction::ExportImage);
    ASSERT_TRUE(inlinePath.imageOptions.outputPath == L"inline.png");
    ASSERT_EQ(7680, inlinePath.imageOptions.plan.width);
    ASSERT_EQ(4320, inlinePath.imageOptions.plan.height);

    const auto altOut = ParseMovieCli({ L"--export-image", L"-o", L"poster_16k.png", L"--resolution", L"16k" });
    ASSERT_TRUE(altOut.action == CliAction::ExportImage);
    ASSERT_TRUE(altOut.imageOptions.outputPath == L"poster_16k.png");
    ASSERT_EQ(15360, altOut.imageOptions.plan.width);
    ASSERT_EQ(8640, altOut.imageOptions.plan.height);

    const auto alias16k = ParseMovieCli({ L"--export-image", L"a.png", L"--resolution", L"8640p" });
    ASSERT_TRUE(alias16k.action == CliAction::ExportImage);
    ASSERT_EQ(15360, alias16k.imageOptions.plan.width);
    ASSERT_EQ(8640, alias16k.imageOptions.plan.height);

    const auto portrait16k = ParseMovieCli({ L"--export-image", L"tall.png", L"--resolution", L"8640x15360" });
    ASSERT_TRUE(portrait16k.action == CliAction::ExportImage);
    ASSERT_EQ(8640, portrait16k.imageOptions.plan.width);
    ASSERT_EQ(15360, portrait16k.imageOptions.plan.height);

    const auto helpCmd = ParseMovieCli({ L"--export-image", L"/?" });
    ASSERT_TRUE(helpCmd.action == CliAction::ShowHelp);

    // Config JSON round-trip + overrides.
    FractalConfig cfg;
    cfg.fractalType = FractalType::Mandelbrot;
    BigFloat hx, hy;
    ASSERT_TRUE(BigFloat::TryParse("-0.743643887037158704752191506114774", hx));
    ASSERT_TRUE(BigFloat::TryParse("0.131825904205311970493132056385139", hy));
    cfg.SetCenter(hx, hy);
    cfg.zoom = 1e25;
    cfg.maxIterations = 1800;
    cfg.coloringMode = ColoringMode::StripeAverage;
    ColorTheme customTheme;
    customTheme.SetStops({ { 0.0f, 5, 10, 20 }, { 1.0f, 250, 240, 220 } });
    DirectionalLightingParams lit{};
    lit.enabled = true;
    lit.azimuthDeg = 90.0f;
    lit.elevationDeg = 35.0f;
    lit.strength = 1.4f;
    const std::wstring jsonW = SerializeViewState(cfg, customTheme, 1.5f, 0.2f, true, 0xFF010203u, lit, true);

    TempFile cfgFile(L".json");
    {
        std::ofstream f(cfgFile.path, std::ios::binary);
        const std::string utf8 = WideToUtf8Ascii(jsonW);
        f.write(utf8.data(), static_cast<std::streamsize>(utf8.size()));
    }

    const auto fromCfg = ParseMovieCli({
        L"--export-image", L"cfg.png",
        L"--config", cfgFile.path.wstring(),
        L"--resolution", L"16k",
        L"--cpu"
    });
    ASSERT_TRUE(fromCfg.action == CliAction::ExportImage);
    const ImagePlan& ip = fromCfg.imageOptions.plan;
    ASSERT_EQ(15360, ip.width);
    ASSERT_EQ(8640, ip.height);
    ASSERT_FALSE(ip.useGpu);
    ASSERT_TRUE((ip.view.hpCenterX - hx).Abs().ToDouble() < 1e-30);
    ASSERT_TRUE((ip.view.hpCenterY - hy).Abs().ToDouble() < 1e-30);
    ASSERT_NEAR(1e25, ip.view.zoom, 1e13);
    ASSERT_EQ(1800, ip.view.maxIterations);
    ASSERT_TRUE(ip.view.coloringMode == ColoringMode::StripeAverage);
    ASSERT_TRUE(ip.palette.histogramEqualize);
    ASSERT_TRUE(ip.palette.lighting.enabled);
    ASSERT_NEAR(90.0f, ip.palette.lighting.azimuthDeg, 1e-4f);
    ASSERT_NEAR(35.0f, ip.palette.lighting.elevationDeg, 1e-4f);
    ASSERT_NEAR(1.4f, ip.palette.lighting.strength, 1e-4f);
    ASSERT_NEAR(1.5f, ip.palette.frequency, 1e-5f);
    ASSERT_NEAR(0.2f, ip.palette.phaseOffset, 1e-5f);
    ASSERT_TRUE(ip.palette.invert);
    ASSERT_EQ(0xFF010203u, ip.palette.interiorColor);
    ASSERT_TRUE(ip.palette.theme.CurrentPreset() == PresetTheme::Custom);
    ASSERT_EQ(static_cast<size_t>(2), ip.palette.theme.Stops().size());
    ASSERT_EQ(5, ip.palette.theme.Stops()[0].r);
    ASSERT_EQ(250, ip.palette.theme.Stops()[1].r);

    // Reject conflicting & out-of-range arguments.
    const std::vector<std::vector<std::wstring>> invalidCases = {
        { L"--export-image" },
        { L"--export-image=" },
        { L"--export-image", L"a.png", L"-o", L"b.png" },
        { L"--export-image", L"a.png", L"--export-movie", L"b.mp4" },
        { L"--export-image", L"a.png", L"--ascii" },
        { L"--export-image", L"a.png", L"--fps", L"30" },
        { L"--export-image", L"a.png", L"--duration", L"10" },
        { L"--export-image", L"a.png", L"--codec", L"hevc" },
        { L"--export-image", L"a.png", L"--no-motion-smoothing" },
        { L"--export-image", L"a.png", L"--cycle-speed", L"0.5" },
        { L"--export-image", L"a.png", L"--target-x", L"0" },
        { L"--export-image", L"a.png", L"--direction", L"in" },
        { L"--export-image", L"a.png", L"--zoom-speed", L"1.5" },
        { L"--export-image", L"a.png", L"--end-zoom", L"100" },
        { L"--export-image", L"a.png", L"--auto-target" },
        { L"--export-image", L"a.png", L"--seed", L"42" },
        { L"--export-image", L"a.png", L"--once" },
        { L"--export-image", L"a.png", L"--cols", L"80" },
        { L"--export-image", L"a.png", L"--no-color" },
        { L"--export-image", L"a.png", L"--resolution", L"16384x16384" },
        { L"--export-image", L"a.png", L"--width", L"20000" },
        { L"--export-movie", L"a.mp4", L"--resolution", L"16k" },
        { L"--export-movie", L"a.mp4", L"--width", L"15360" },
        { L"--export-movie", L"a.mp4", L"--height", L"8640" }
    };
    for (const auto& args : invalidCases)
    {
        const auto res = ParseMovieCli(args);
        ASSERT_TRUE(res.action == CliAction::Error);
        ASSERT_FALSE(res.errorMessage.empty());
    }
}

TEST_CASE(ImageExport, CliFormatsProgressAndRunsHeadlessExportAndCancellation)
{
    ImagePlan p;
    p.width = 3840;
    p.height = 2160;

    ImageProgress mid{};
    mid.completedRows = 540;
    mid.totalRows = 2160;
    mid.elapsedSeconds = 4.5;
    const std::wstring midLine = FormatImageCliProgressLine(mid, p);
    ASSERT_TRUE(midLine.find(L"Rows: 540/2160") != std::wstring::npos);
    ASSERT_TRUE(midLine.find(L"25.0%") != std::wstring::npos);
    ASSERT_TRUE(midLine.find(L"Elapsed: 00:00:04.5") != std::wstring::npos);

    ImageProgress fin{};
    fin.completedRows = 2160;
    fin.totalRows = 2160;
    fin.finalizing = true;
    fin.elapsedSeconds = 12.0;
    const std::wstring finLine = FormatImageCliProgressLine(fin, p);
    ASSERT_TRUE(finLine.find(L"Finalizing PNG") != std::wstring::npos);
    ASSERT_TRUE(finLine.find(L"Rows: 2160/2160") != std::wstring::npos);

    // End-to-end headless CLI PNG export.
    TempFile outPng(L".png");
    const auto parsed = ParseMovieCli({
        L"--export-image", outPng.path.wstring(),
        L"--bookmark", L"Seahorse Valley",
        L"--resolution", L"160x90",
        L"--iterations", L"300",
        L"--theme", L"inferno",
        L"--lighting"
    });
    ASSERT_TRUE(parsed.action == CliAction::ExportImage);

    std::wostringstream out, err;
    ASSERT_EQ(0, RunImageExportCli(parsed.imageOptions, out, err, nullptr, false));
    ASSERT_TRUE(err.str().empty());
    ASSERT_TRUE(out.str().find(L"Exporting image:") != std::wstring::npos);
    ASSERT_TRUE(out.str().find(L"Rows: 90/90") != std::wstring::npos);
    ASSERT_TRUE(out.str().find(L"Export complete:") != std::wstring::npos);

    int decW = 0, decH = 0;
    const auto pixels = DecodePngWic(outPng.path, decW, decH);
    ASSERT_EQ(160, decW);
    ASSERT_EQ(90, decH);
    std::set<uint32_t> uniqueColors(pixels.begin(), pixels.end());
    ASSERT_TRUE(uniqueColors.size() > 16);

    // Interactive console updates use carriage return.
    TempFile ttyPng(L".png");
    auto ttyOpts = parsed.imageOptions;
    ttyOpts.outputPath = ttyPng.path.wstring();
    std::wostringstream ttyOut, ttyErr;
    ASSERT_EQ(0, RunImageExportCli(ttyOpts, ttyOut, ttyErr, nullptr, true));
    ASSERT_TRUE(ttyErr.str().empty());
    ASSERT_TRUE(ttyOut.str().find(L"\rRows: ") != std::wstring::npos);

    // Quiet mode produces no stdout/stderr while still writing the PNG.
    TempFile quietPng(L".png");
    auto quietOpts = parsed.imageOptions;
    quietOpts.outputPath = quietPng.path.wstring();
    quietOpts.quiet = true;
    std::wostringstream qOut, qErr;
    ASSERT_EQ(0, RunImageExportCli(quietOpts, qOut, qErr, nullptr, false));
    ASSERT_TRUE(qOut.str().empty());
    ASSERT_TRUE(qErr.str().empty());
    ASSERT_FALSE(ReadBytes(quietPng.path).empty());

    // Cancellation returns exit code 130 and leaves existing file untouched.
    TempFile cancelPng(L".png");
    const std::string sentinel = "keep-existing-png";
    {
        std::ofstream f(cancelPng.path, std::ios::binary);
        f.write(sentinel.data(), static_cast<std::streamsize>(sentinel.size()));
    }
    auto cancelOpts = parsed.imageOptions;
    cancelOpts.outputPath = cancelPng.path.wstring();
    std::atomic<bool> cancel{ true };
    std::wostringstream cOut, cErr;
    ASSERT_EQ(130, RunImageExportCli(cancelOpts, cOut, cErr, &cancel, false));
    ASSERT_TRUE(cErr.str().find(L"canceled") != std::wstring::npos);
    ASSERT_TRUE(ReadBytes(cancelPng.path) == sentinel);
}

TEST_CASE(ImageExport, UnifiedBandRendererStillImageAndPartialResumeParity)
{
    std::atomic<bool> cancel{ false };
    ImagePlan plan;
    plan.width = 128;
    plan.height = 64;
    plan.view.fractalType = FractalType::BurningShip;
    plan.view.SetCenter(-1.75, 0.03125);
    plan.view.zoom = 32.0;
    plan.view.maxIterations = 200;
    plan.palette.theme.SetPreset(PresetTheme::Inferno);
    plan.palette.lighting.enabled = true;
    plan.palette.lighting.azimuthDeg = 120.0f;
    plan.palette.lighting.elevationDeg = 40.0f;
    plan.palette.lighting.strength = 0.9f;
    plan.useGpu = false;

    FractalEngine engine(ExecutionMode::Automatic);
    const auto singleBand = RenderStillImage(plan, cancel, {}, 64, &engine);
    const auto multiBand11 = RenderStillImage(plan, cancel, {}, 11, &engine);
    const auto oneRowBands = RenderStillImage(plan, cancel, {}, 1, &engine);

    ASSERT_EQ(static_cast<size_t>(plan.width) * static_cast<size_t>(plan.height), singleBand.size());
    ASSERT_TRUE(singleBand == multiBand11);
    ASSERT_TRUE(singleBand == oneRowBands);

    // Verify partial mid-image resume (simulating GPU-to-CPU mid-image fallback at row 23) is bit-identical.
    std::vector<uint32_t> resumed(singleBand.begin(), singleBand.begin() + static_cast<ptrdiff_t>(23) * plan.width);
    resumed.resize(singleBand.size(), 0u);
    const bool ok = detail::RenderBandedRect(
        plan.RenderCamera(), 0, 0, plan.width, plan.height, 23, 7,
        plan.palette.theme, plan.palette, nullptr, engine, cancel,
        [&](const detail::HorizontalBandSlice& slice, const uint32_t* vis, int subW, int leftHalo)
        {
            detail::CopyVisibleBandToRect(
                resumed.data(), plan.width, 0, slice.globalRow, plan.width, slice.visibleRows, vis, subW, leftHalo);
            return true;
        });
    ASSERT_TRUE(ok);
    ASSERT_TRUE(singleBand == resumed);
}

TEST_CASE(ImageExport, PngMetadata_EmbedAndReadRoundTripPreservesPixelsAndDeepState)
{
    // 1. Direct WritePngFile with embedded metadata preserves exact WIC-decoded pixels & deep state.
    const int w = 24;
    const int h = 16;
    std::vector<uint32_t> pixels(static_cast<size_t>(w) * static_cast<size_t>(h));
    for (int y = 0; y < h; ++y)
    {
        for (int x = 0; x < w; ++x)
        {
            const uint32_t r = static_cast<uint32_t>((x * 11) & 0xFF);
            const uint32_t g = static_cast<uint32_t>((y * 15) & 0xFF);
            const uint32_t b = static_cast<uint32_t>(((x + y) * 7) & 0xFF);
            pixels[static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)] =
                0xFF000000u | (r << 16) | (g << 8) | b;
        }
    }

    ViewState rich{};
    rich.config.fractalType = FractalType::Mandelbrot;
    rich.config.width = w;
    rich.config.height = h;
    rich.config.zoom = 1e60;
    const double pixelSpan = (3.0 / rich.config.zoom) / static_cast<double>(w);
    rich.config.SetCenter(
        BigFloat("-0.743643887037158704752191506114774") + BigFloat(pixelSpan * 0.25),
        BigFloat("0.131825904205311970493132056385139") - BigFloat(pixelSpan * 0.5));
    rich.config.maxIterations = 4321;
    rich.config.smooth = false;
    rich.config.coloringMode = ColoringMode::OrbitTrapRing;
    rich.palette.theme.SetStops({ { 0.0f, 5, 10, 20 }, { 0.4f, 220, 80, 15 }, { 1.0f, 250, 240, 200 } });
    rich.palette.frequency = 1.65f;
    rich.palette.phaseOffset = 0.275f;
    rich.palette.invert = true;
    rich.palette.histogramEqualize = true;
    rich.palette.lighting.enabled = true;
    rich.palette.lighting.azimuthDeg = 215.0f;
    rich.palette.lighting.elevationDeg = 32.0f;
    rich.palette.lighting.strength = 1.45f;

    TempFile directPng(L".png");
    WritePngFile(directPng.path.wstring(), w, h, pixels.data(), SerializeViewStateUtf8(rich));

    int decW = 0, decH = 0;
    const auto decoded = DecodePngWic(directPng.path, decW, decH);
    ASSERT_EQ(w, decW);
    ASSERT_EQ(h, decH);
    ASSERT_TRUE(decoded == pixels);

    const auto extracted = ReadPngMetadataFromFile(directPng.path);
    ASSERT_TRUE(extracted.has_value());
    const std::string loadedViaUnified = LoadViewStateJsonFromFile(directPng.path);
    ASSERT_TRUE(loadedViaUnified == *extracted);

    ViewState restored{};
    bool loadedIters = false;
    ApplyViewStateJson(loadedViaUnified, restored, loadedIters);
    ASSERT_TRUE(loadedIters);
    ASSERT_TRUE(restored.config.fractalType == FractalType::Mandelbrot);
    ASSERT_FALSE(restored.config.juliaSet);
    ASSERT_EQ(4321, restored.config.maxIterations);
    ASSERT_FALSE(restored.config.smooth);
    ASSERT_TRUE(restored.config.coloringMode == ColoringMode::OrbitTrapRing);
    ASSERT_NEAR(rich.config.zoom, restored.config.zoom, rich.config.zoom * 1e-12);
    ASSERT_LT(std::abs((restored.config.hpCenterX - rich.config.hpCenterX).ToDouble()) / pixelSpan, 0.001);
    ASSERT_LT(std::abs((restored.config.hpCenterY - rich.config.hpCenterY).ToDouble()) / pixelSpan, 0.001);
    ASSERT_TRUE(restored.palette.theme.CurrentPreset() == PresetTheme::Custom);
    ASSERT_EQ(static_cast<size_t>(3), restored.palette.theme.Stops().size());
    ASSERT_EQ(220, static_cast<int>(restored.palette.theme.Stops()[1].r));
    ASSERT_NEAR(1.65f, restored.palette.frequency, 1e-5f);
    ASSERT_NEAR(0.275f, restored.palette.phaseOffset, 1e-5f);
    ASSERT_TRUE(restored.palette.invert);
    ASSERT_TRUE(restored.palette.histogramEqualize);
    ASSERT_TRUE(restored.palette.lighting.enabled);
    ASSERT_NEAR(215.0f, restored.palette.lighting.azimuthDeg, 1e-4f);
    ASSERT_NEAR(32.0f, restored.palette.lighting.elevationDeg, 1e-4f);
    ASSERT_NEAR(1.45f, restored.palette.lighting.strength, 1e-4f);

    // 2. Streaming ImageExporter embeds Julia ViewState metadata automatically.
    ImagePlan plan;
    plan.width = 48;
    plan.height = 32;
    plan.view.fractalType = FractalType::BurningShip;
    plan.view.juliaSet = true;
    plan.view.juliaX = BigFloat("-0.4251234567890123456789");
    plan.view.juliaY = BigFloat("0.5129876543210987654321");
    plan.view.SetCenter(BigFloat("0.125"), BigFloat("-0.25"));
    plan.view.zoom = 12.5;
    plan.view.maxIterations = 240;
    plan.palette.theme.SetPreset(PresetTheme::Inferno);
    plan.useGpu = false;

    TempFile exporterPng(L".png");
    {
        ImageExporter exporter(plan, exporterPng.path.wstring());
        ASSERT_TRUE(WaitForExporter(exporter));
        const auto prog = exporter.Progress();
        ASSERT_TRUE(prog.finished && !prog.canceled && prog.error.empty());
    }

    int expW = 0, expH = 0;
    const auto expPixels = DecodePngWic(exporterPng.path, expW, expH);
    ASSERT_EQ(48, expW);
    ASSERT_EQ(32, expH);
    ASSERT_EQ(static_cast<size_t>(48 * 32), expPixels.size());

    ViewState restoredJulia{};
    bool juliaIters = false;
    ApplyViewStateJson(LoadViewStateJsonFromFile(exporterPng.path), restoredJulia, juliaIters);
    ASSERT_TRUE(juliaIters);
    ASSERT_TRUE(restoredJulia.config.fractalType == FractalType::BurningShip);
    ASSERT_TRUE(restoredJulia.config.juliaSet);
    ASSERT_NEAR(0.125, restoredJulia.config.CenterX(), 1e-12);
    ASSERT_NEAR(-0.25, restoredJulia.config.CenterY(), 1e-12);
    ASSERT_NEAR(12.5, restoredJulia.config.zoom, 1e-9);
    ASSERT_LT(std::abs((restoredJulia.config.juliaX - plan.view.juliaX).ToDouble()), 1e-20);
    ASSERT_LT(std::abs((restoredJulia.config.juliaY - plan.view.juliaY).ToDouble()), 1e-20);
    ASSERT_EQ(240, restoredJulia.config.maxIterations);
    ASSERT_TRUE(restoredJulia.palette.theme.CurrentPreset() == PresetTheme::Inferno);
}

TEST_CASE(ImageExport, PngMetadata_ReadsBothITXtAndTExtAndRejectsCorruptOrMissing)
{
    // Helper to build a minimal PNG chunk with valid PNG CRC-32.
    auto makeChunk = [](const char type[4], const std::string& data) -> std::string
    {
        auto crc32 = [](const uint8_t* ptr, size_t len) -> uint32_t
        {
            uint32_t c = 0xFFFFFFFFu;
            for (size_t i = 0; i < len; ++i)
            {
                c ^= ptr[i];
                for (int k = 0; k < 8; ++k) c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            }
            return c ^ 0xFFFFFFFFu;
        };
        std::string buf;
        const uint32_t len = static_cast<uint32_t>(data.size());
        buf.push_back(static_cast<char>((len >> 24) & 0xFFu));
        buf.push_back(static_cast<char>((len >> 16) & 0xFFu));
        buf.push_back(static_cast<char>((len >> 8) & 0xFFu));
        buf.push_back(static_cast<char>(len & 0xFFu));
        buf.append(type, 4);
        buf.append(data);
        const uint32_t crc = crc32(reinterpret_cast<const uint8_t*>(buf.data() + 4), 4 + data.size());
        buf.push_back(static_cast<char>((crc >> 24) & 0xFFu));
        buf.push_back(static_cast<char>((crc >> 16) & 0xFFu));
        buf.push_back(static_cast<char>((crc >> 8) & 0xFFu));
        buf.push_back(static_cast<char>(crc & 0xFFu));
        return buf;
    };

    const std::string pngSig("\x89PNG\r\n\x1a\n", 8);
    const std::string ihdr = makeChunk("IHDR", std::string(13, '\0'));
    const std::string iend = makeChunk("IEND", "");
    const std::string sampleJson = R"({"zoom":42.5})";

    // 1. Plain PNG without metadata returns nullopt and LoadViewStateJsonFromFile throws.
    {
        const std::vector<uint32_t> px(4, 0xFF112233u);
        TempFile plainPng(L".png");
        WritePngFile(plainPng.path.wstring(), 2, 2, px.data());
        ASSERT_FALSE(ReadPngMetadataFromFile(plainPng.path).has_value());
        ASSERT_THROWS(LoadViewStateJsonFromFile(plainPng.path), std::invalid_argument);
    }

    // 2. Legacy tEXt chunk (including ISO-8859-1 bytes > 0x7F) is read and converted to UTF-8 cleanly.
    {
        std::string payload(kPngViewStateMetadataKeyword);
        payload.push_back('\0');
        payload += R"({"note":"caf)";
        payload.push_back(static_cast<char>(0xE9)); // Latin-1 'e' with acute
        payload.push_back(static_cast<char>(0xB0)); // Latin-1 degree sign
        payload += R"(","zoom":42.5})";
        const std::string pngBytes = pngSig + ihdr + makeChunk("tEXt", payload) + iend;
        std::istringstream in(pngBytes, std::ios::binary);
        const auto found = ReadPngMetadataFromStream(in);
        ASSERT_TRUE(found.has_value());
        const std::string expectedUtf8 = std::string(R"({"note":"caf)") + "\xC3\xA9\xC2\xB0" + R"(","zoom":42.5})";
        ASSERT_TRUE(*found == expectedUtf8);
    }

    // 2b. Uncompressed UTF-8 iTXt chunk with language tag, translated keyword, and non-ASCII text.
    {
        const std::string utf8Json = std::string(R"({"label":"Mandelbrot )") + "\xCF\x80 \xE2\x98\x85" + R"(","zoom":7.5})";
        std::string payload(kPngViewStateMetadataKeyword);
        payload.push_back('\0'); // NUL after keyword
        payload.push_back('\0'); // compression flag = 0 (uncompressed)
        payload.push_back('\0'); // compression method = 0
        payload += "en-US";      // language tag
        payload.push_back('\0');
        payload += "Config";     // translated keyword
        payload.push_back('\0');
        payload += utf8Json;
        const std::string pngBytes = pngSig + ihdr + makeChunk("iTXt", payload) + iend;
        std::istringstream in(pngBytes, std::ios::binary);
        const auto found = ReadPngMetadataFromStream(in);
        ASSERT_TRUE(found.has_value());
        ASSERT_TRUE(*found == utf8Json);
    }

    // 3. Corrupted CRC-32 on matching iTXt chunk is ignored safely.
    {
        std::string payload(kPngViewStateMetadataKeyword);
        payload.append("\0\0\0\0\0", 5);
        payload += sampleJson;
        std::string chunk = makeChunk("iTXt", payload);
        chunk.back() ^= 0x55; // Corrupt CRC byte
        const std::string pngBytes = pngSig + ihdr + chunk + iend;
        std::istringstream in(pngBytes, std::ios::binary);
        ASSERT_FALSE(ReadPngMetadataFromStream(in).has_value());
    }

    // 4. Truncated / oversized chunk lengths (0x7FFFFFFF and > 0x7FFFFFFF PNG spec limit 0x80000000)
    //    are rejected safely without OOM.
    for (const char* lenBytes : { "\x7F\xFF\xFF\xFF", "\x80\x00\x00\x00" })
    {
        std::string badChunk;
        badChunk.append(lenBytes, 4);
        badChunk.append("iTXt", 4);
        badChunk.append("short");
        const std::string pngBytes = pngSig + ihdr + badChunk;
        std::istringstream in(pngBytes, std::ios::binary);
        ASSERT_FALSE(ReadPngMetadataFromStream(in).has_value());
    }

    // 4b. Compressed iTXt (compression flag = 1), corrupt tEXt CRC, and metadata placed after IEND are ignored.
    {
        std::string compPayload(kPngViewStateMetadataKeyword);
        compPayload.push_back('\0');
        compPayload.push_back('\x01'); // compressed flag = 1 (unsupported)
        compPayload.push_back('\0');
        compPayload.push_back('\0');
        compPayload.push_back('\0');
        compPayload += sampleJson;
        std::istringstream inComp(pngSig + ihdr + makeChunk("iTXt", compPayload) + iend, std::ios::binary);
        ASSERT_FALSE(ReadPngMetadataFromStream(inComp).has_value());

        std::string badTextChunk = makeChunk("tEXt", std::string(kPngViewStateMetadataKeyword) + '\0' + sampleJson);
        badTextChunk.back() ^= 0xAA;
        std::istringstream inBadText(pngSig + ihdr + badTextChunk + iend, std::ios::binary);
        ASSERT_FALSE(ReadPngMetadataFromStream(inBadText).has_value());

        std::string validText = makeChunk("tEXt", std::string(kPngViewStateMetadataKeyword) + '\0' + sampleJson);
        std::istringstream inAfterIend(pngSig + ihdr + iend + validText, std::ios::binary);
        ASSERT_FALSE(ReadPngMetadataFromStream(inAfterIend).has_value());
    }

    // 5. Non-PNG bytes return false for HasPngSignature and nullopt for ReadPngMetadataFromStream.
    {
        const std::string notPng = R"({"zoom": 10.0})";
        ASSERT_FALSE(HasPngSignature(notPng));
        std::istringstream in(notPng, std::ios::binary);
        ASSERT_FALSE(ReadPngMetadataFromStream(in).has_value());
    }

    // 6. LoadViewStateJsonFromFile detects PNG vs JSON by file signature regardless of extension,
    //    and rejects missing or empty files cleanly.
    {
        const std::vector<uint32_t> px(4, 0xFF445566u);
        TempFile extensionlessPng(L"");
        WritePngFile(extensionlessPng.path.wstring(), 2, 2, px.data(), sampleJson);
        bool wasPng = false;
        const std::string loadedPng = LoadViewStateJsonFromFile(extensionlessPng.path, &wasPng);
        ASSERT_TRUE(wasPng);
        ASSERT_TRUE(loadedPng == sampleJson);

        TempFile jsonFile(L".json");
        {
            std::ofstream out(jsonFile.path, std::ios::binary);
            out << sampleJson;
        }
        bool wasJsonPng = true;
        const std::string loadedJson = LoadViewStateJsonFromFile(jsonFile.path, &wasJsonPng);
        ASSERT_FALSE(wasJsonPng);
        ASSERT_TRUE(loadedJson == sampleJson);

        TempFile emptyFile(L".json");
        {
            std::ofstream out(emptyFile.path, std::ios::binary);
        }
        ASSERT_THROWS(LoadViewStateJsonFromFile(emptyFile.path), std::invalid_argument);
        ASSERT_THROWS(LoadViewStateJsonFromFile(emptyFile.path.wstring() + L".missing"), std::runtime_error);
    }
}

TEST_CASE(ImageExport, BandedDemAndInteriorColoringMatchFullFrameAndRoundTripPngMetadata)
{
    std::atomic<bool> cancel{ false };

    // 1. Banded rendering with DEM + InteriorDistance + 3D Directional Relief Lighting
    //    must match full-frame rendering without horizontal band seams (validates MakeSubRectCamera
    //    demSpanOverride propagation and domain-isolated Sobel halo rows).
    ImagePlan plan;
    plan.width = 128;
    plan.height = 84;
    plan.view.fractalType = FractalType::Mandelbrot;
    plan.view.SetCenter(-0.75, 0.0);
    plan.view.zoom = 1.2;
    plan.view.maxIterations = 300;
    plan.view.coloringMode = ColoringMode::DistanceEstimate;
    plan.view.interiorColoringMode = InteriorColoringMode::InteriorDistance;
    plan.palette.theme.SetPreset(PresetTheme::Inferno);
    plan.palette.lighting.enabled = true;
    plan.palette.lighting.azimuthDeg = 135.0f;
    plan.palette.lighting.elevationDeg = 40.0f;
    plan.palette.lighting.strength = 1.25f;
    plan.useGpu = false;

    // Verify MakeSubRectCamera propagates full-frame DEM span into cropped sub-rectangles.
    {
        FractalConfig fullCam = plan.view;
        fullCam.width = plan.width;
        fullCam.height = plan.height;
        const FractalConfig subCam = detail::MakeSubRectCamera(fullCam, 16, 48, 30).subCamera;
        ASSERT_GT(subCam.demSpanOverride, 0.0);
        ASSERT_NEAR(ComputeDemLogRefStep(fullCam), ComputeDemLogRefStep(subCam), 1e-12);
    }

    const auto fullPixels = RenderStillImage(plan, cancel, {}, plan.height);
    const auto bandedPixels = RenderStillImage(plan, cancel, {}, 19);
    ASSERT_EQ(fullPixels.size(), bandedPixels.size());
    std::set<uint32_t> distinctColors;
    for (size_t i = 0; i < fullPixels.size(); ++i)
    {
        ASSERT_EQ(0xFF000000u, fullPixels[i] & 0xFF000000u);
        distinctColors.insert(fullPixels[i]);
        ASSERT_LE(MaxChannelDiff(fullPixels[i], bandedPixels[i]), 1);
    }
    ASSERT_GT(distinctColors.size(), static_cast<size_t>(100));

    // 2. Embedded PNG iTXt metadata round-trips DistanceEstimate and InteriorDistance identically.
    TempFile outPng(L".png");
    {
        ImageExporter exporter(plan, outPng.path.wstring());
        ASSERT_TRUE(WaitForExporter(exporter));
        const auto prog = exporter.Progress();
        ASSERT_TRUE(prog.finished && !prog.canceled && prog.error.empty());
    }
    bool wasPng = false;
    const std::string extracted = LoadViewStateJsonFromFile(outPng.path, &wasPng);
    ASSERT_TRUE(wasPng);

    ViewState restored{};
    bool loadedIters = false;
    ApplyViewStateJson(extracted, restored, loadedIters);
    ASSERT_TRUE(restored.config.coloringMode == ColoringMode::DistanceEstimate);
    ASSERT_TRUE(restored.config.interiorColoringMode == InteriorColoringMode::InteriorDistance);
}

TEST_CASE(ExportPathUtils, ExtendedPathsScopedStagingAndExceptionWide)
{
    // 1. ToExtendedWin32Path: short path stays unprefixed, >=248 local gets \\?\, >=248 UNC gets \\?\UNC\,
    //    and already-prefixed paths pass through unchanged.
    const std::wstring alreadyPrefixed = L"\\\\?\\C:\\temp\\file.png";
    ASSERT_TRUE(detail::ToExtendedWin32Path(alreadyPrefixed) == alreadyPrefixed);
    const std::wstring shortPath = L"C:\\short.png";
    ASSERT_TRUE(detail::ToExtendedWin32Path(shortPath) == shortPath);
    const std::wstring longLocal = L"C:\\" + std::wstring(260, L'a') + L"\\out.png";
    ASSERT_TRUE(detail::ToExtendedWin32Path(longLocal).rfind(L"\\\\?\\C:\\", 0) == 0);
    const std::wstring longUnc = L"\\\\server\\share\\" + std::wstring(250, L'b') + L"\\out.png";
    ASSERT_TRUE(detail::ToExtendedWin32Path(longUnc).rfind(L"\\\\?\\UNC\\server\\share\\", 0) == 0);

    // 2. ExceptionMessageToWide handles UTF-8 messages and empty-message fallbacks cleanly.
    const std::runtime_error utf8Err("Failed: caf\xC3\xA9");
    ASSERT_TRUE(detail::ExceptionMessageToWide(utf8Err, L"fallback") == L"Failed: caf\u00E9");
    const std::runtime_error emptyErr("");
    ASSERT_TRUE(detail::ExceptionMessageToWide(emptyErr, L"fallback") == L"fallback");

    // 3. ScopedStagingFile cleans up on RAII unwind without Commit, atomically replaces destination on Commit,
    //    and treats a second Commit as a safe no-op.
    TempFile destFile(L".dat");
    {
        std::ofstream orig(destFile.path, std::ios::binary);
        orig << "original";
    }
    std::wstring uncommittedStagePath;
    {
        detail::ScopedStagingFile stage(destFile.path.wstring(), "stage");
        uncommittedStagePath = stage.StagingPath();
        ASSERT_TRUE(std::filesystem::exists(std::filesystem::path(uncommittedStagePath)));
        std::ofstream out(std::filesystem::path(uncommittedStagePath), std::ios::binary);
        out << "aborted";
    }
    ASSERT_FALSE(std::filesystem::exists(std::filesystem::path(uncommittedStagePath)));
    ASSERT_TRUE(ReadBytes(destFile.path) == "original");

    {
        detail::ScopedStagingFile stage(destFile.path.wstring(), "stage");
        const std::wstring stagePath = stage.StagingPath();
        {
            std::ofstream out(std::filesystem::path(stagePath), std::ios::binary);
            out << "committed";
        }
        stage.Commit("commit");
        stage.Commit("commit-twice-noop");
        ASSERT_FALSE(std::filesystem::exists(std::filesystem::path(stagePath)));
    }
    ASSERT_TRUE(ReadBytes(destFile.path) == "committed");
}

