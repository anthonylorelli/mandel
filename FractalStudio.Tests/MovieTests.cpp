#include "pch.h"
#include "TestHarness.h"
#include "MoviePlan.h"
#include "BandRenderer.h"
#include "MovieWriter.h"
#include "MovieExport.h"
#include "MovieFrameRenderer.h"
#include "MovieZoomPyramid.h"
#include "VideoBitstream.h"
#include "Mp4Muxer.h"
#include "AudioTrack.h"
#include <filesystem>
#include <fstream>
#include <wincodec.h>
#include <wrl/client.h>
#include <d3d11.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mftransform.h>
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfreadwrite.lib")
#pragma comment(lib, "mfuuid.lib")

using namespace Fractal;
using Microsoft::WRL::ComPtr;
#include "MoviePlayback.h"
using MoviePlayback::DecodePlayerFrame;

namespace
{
    MoviePlan SmallMovie()
    {
        MoviePlan p; p.width = 32; p.height = 24; p.seconds = 1; p.fps = 24;
        p.start.SetCenter(-0.75, 0); p.start.zoom = 1; p.start.maxIterations = 128;
        p.targetX = BigFloat(-0.73); p.targetY = BigFloat(0.1); p.endZoom = 4;
        p.motionSmoothing = false; return p;
    }
    struct File
    {
        std::filesystem::path dir;
        std::filesystem::path path;
        File()
        {
            static std::atomic<uint64_t> next{};
            dir = std::filesystem::temp_directory_path() / (L"fractal-movie-" + std::to_wstring(GetCurrentProcessId()) +
                L"-" + std::to_wstring(GetTickCount64()) + L"-" + std::to_wstring(++next));
            std::error_code ignored;
            std::filesystem::create_directories(dir, ignored);
            path = dir / L"out.mp4";
        }
        ~File()
        {
            std::error_code ignored;
            std::filesystem::remove_all(dir, ignored);
        }
    };
    std::vector<uint8_t> Read(const std::filesystem::path& path)
    {
        std::ifstream stream(path, std::ios::binary);
        return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
    }
    uint32_t U32(const std::vector<uint8_t>& b, size_t at)
    {
        ASSERT_LE(at + 4, b.size()); return (uint32_t(b[at]) << 24) | (uint32_t(b[at + 1]) << 16) | (uint32_t(b[at + 2]) << 8) | b[at + 3];
    }
    void WaitFor(MovieExporter& exporter)
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        while (!exporter.Progress().finished && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        ASSERT_TRUE(exporter.Progress().finished);
    }

    struct ScopedComMf
    {
        HRESULT hrCom{ E_FAIL };
        bool mfStarted{ false };
        ScopedComMf()
        {
            hrCom = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            ASSERT_TRUE(SUCCEEDED(hrCom) || hrCom == RPC_E_CHANGED_MODE);
            ASSERT_TRUE(SUCCEEDED(MFStartup(MF_VERSION)));
            mfStarted = true;
        }
        ~ScopedComMf()
        {
            if (mfStarted) MFShutdown();
            if (SUCCEEDED(hrCom)) CoUninitialize();
        }
    };

    bool HasHevcEncoderMft(int width, int height, int fps)
    {
        if (width <= 0 || height <= 0 || fps <= 0) return false;
        ScopedComMf comMf;

        ComPtr<ID3D11Device> d3dDevice;
        ComPtr<ID3D11DeviceContext> d3dContext;
        ComPtr<IMFDXGIDeviceManager> dxgiManager;
        if (SUCCEEDED(D3D11CreateDevice(
            nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
            D3D11_CREATE_DEVICE_VIDEO_SUPPORT | D3D11_CREATE_DEVICE_BGRA_SUPPORT,
            nullptr, 0, D3D11_SDK_VERSION, &d3dDevice, nullptr, &d3dContext)))
        {
            ComPtr<ID3D10Multithread> multithread;
            if (SUCCEEDED(d3dDevice.As(&multithread)) && multithread)
                multithread->SetMultithreadProtected(TRUE);
            UINT resetToken = 0;
            if (FAILED(MFCreateDXGIDeviceManager(&resetToken, &dxgiManager)) ||
                FAILED(dxgiManager->ResetDevice(d3dDevice.Get(), resetToken)))
            {
                dxgiManager.Reset();
            }
        }

        MFT_REGISTER_TYPE_INFO outInfo{ MFMediaType_Video, MFVideoFormat_HEVC };
        for (bool hw : { true, false })
        {
            const UINT32 flags = hw
                ? (MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_SORTANDFILTER)
                : (MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_ASYNCMFT | MFT_ENUM_FLAG_SORTANDFILTER);
            IMFActivate** activates = nullptr;
            UINT32 count = 0;
            const HRESULT hr = MFTEnumEx(
                MFT_CATEGORY_VIDEO_ENCODER, flags, nullptr, &outInfo, &activates, &count);
            if (FAILED(hr) || !activates) continue;

            const int minDim = hw ? 96 : 64;
            const int evenW = std::max(minDim, (width + 1) & ~1);
            const int evenH = std::max(minDim, (height + 1) & ~1);
            const int mbW = (evenW + 15) & ~15;
            const int mbH = (evenH + 15) & ~15;
            const std::array<std::pair<int, int>, 2> dimCandidates{{{evenW, evenH}, {mbW, mbH}}};
            const size_t numDimCandidates = (evenW == mbW && evenH == mbH) ? 1u : 2u;

            bool supported = false;
            for (UINT32 i = 0; i < count && !supported; ++i)
            {
                if (!activates[i]) continue;
                for (size_t d = 0; d < numDimCandidates && !supported; ++d)
                {
                    const auto [tryW, tryH] = dimCandidates[d];
                    ComPtr<IMFTransform> mft;
                    if (FAILED(activates[i]->ActivateObject(IID_PPV_ARGS(&mft))) || !mft) break;

                    bool d3dAttached = false;
                    bool streamingStarted = false;
                    bool unlockFailed = false;
                    {
                        ComPtr<IMFAttributes> attrs;
                        if (SUCCEEDED(mft->GetAttributes(&attrs)) && attrs)
                        {
                            UINT32 asyncFlag = 0;
                            attrs->GetUINT32(MF_TRANSFORM_ASYNC, &asyncFlag);
                            if (asyncFlag != 0 && FAILED(attrs->SetUINT32(MF_TRANSFORM_ASYNC_UNLOCK, TRUE)))
                            {
                                unlockFailed = true;
                            }
                            else
                            {
                                UINT32 d3dAware = 0;
                                attrs->GetUINT32(MF_SA_D3D11_AWARE, &d3dAware);
                                if (hw && d3dAware != 0 && dxgiManager &&
                                    SUCCEEDED(mft->ProcessMessage(
                                        MFT_MESSAGE_SET_D3D_MANAGER,
                                        reinterpret_cast<ULONG_PTR>(dxgiManager.Get()))))
                                {
                                    d3dAttached = true;
                                }
                            }
                        }
                    }
                    if (unlockFailed)
                    {
                        mft.Reset();
                        activates[i]->ShutdownObject();
                        break;
                    }

                    DWORD inId = 0, outId = 0;
                    if (FAILED(mft->GetStreamIDs(1, &inId, 1, &outId))) { inId = 0; outId = 0; }

                    const uint64_t pixelsPerSec = static_cast<uint64_t>(tryW) * tryH * fps;
                    const UINT32 idealBitrate = static_cast<UINT32>(
                        std::clamp<uint64_t>(pixelsPerSec * 3 / 5, 6'000'000ULL, 150'000'000ULL));
                    const std::array<UINT32, 3> bitrates{{
                        idealBitrate,
                        std::min<UINT32>(idealBitrate, 100'000'000u),
                        std::min<UINT32>(idealBitrate, 50'000'000u)}};

                    bool outOk = false;
                    UINT32 prevBitrate = 0;
                    for (UINT32 bitrate : bitrates)
                    {
                        if (bitrate == prevBitrate) continue;
                        prevBitrate = bitrate;
                        ComPtr<IMFMediaType> outType;
                        if (FAILED(MFCreateMediaType(&outType))) continue;
                        outType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
                        outType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_HEVC);
                        outType->SetUINT32(MF_MT_AVG_BITRATE, bitrate);
                        outType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
                        outType->SetUINT32(MF_MT_MAX_KEYFRAME_SPACING, static_cast<UINT32>(std::max(1, fps * 2)));
                        MFSetAttributeSize(outType.Get(), MF_MT_FRAME_SIZE, static_cast<UINT32>(tryW), static_cast<UINT32>(tryH));
                        MFSetAttributeRatio(outType.Get(), MF_MT_FRAME_RATE, static_cast<UINT32>(fps), 1u);
                        MFSetAttributeRatio(outType.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1u, 1u);
                        if (SUCCEEDED(mft->SetOutputType(outId, outType.Get(), 0)))
                        {
                            outOk = true;
                            break;
                        }
                    }

                    if (outOk)
                    {
                        ComPtr<IMFMediaType> inType;
                        if (SUCCEEDED(MFCreateMediaType(&inType)))
                        {
                            inType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
                            inType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
                            inType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
                            MFSetAttributeSize(inType.Get(), MF_MT_FRAME_SIZE, static_cast<UINT32>(tryW), static_cast<UINT32>(tryH));
                            MFSetAttributeRatio(inType.Get(), MF_MT_FRAME_RATE, static_cast<UINT32>(fps), 1u);
                            MFSetAttributeRatio(inType.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1u, 1u);
                            inType->SetUINT32(MF_MT_VIDEO_PRIMARIES, MFVideoPrimaries_BT709);
                            inType->SetUINT32(MF_MT_TRANSFER_FUNCTION, MFVideoTransFunc_709);
                            inType->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709);
                            inType->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_0_255);
                            bool inOk = SUCCEEDED(mft->SetInputType(inId, inType.Get(), 0));
                            if (!inOk)
                            {
                                inType->DeleteItem(MF_MT_VIDEO_NOMINAL_RANGE);
                                inOk = SUCCEEDED(mft->SetInputType(inId, inType.Get(), 0));
                            }
                            if (inOk && SUCCEEDED(mft->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0)))
                            {
                                streamingStarted = true;
                                if (SUCCEEDED(mft->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0)))
                                {
                                    supported = true;
                                }
                            }
                        }
                    }

                    if (streamingStarted)
                    {
                        mft->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
                    }
                    if (d3dAttached)
                    {
                        mft->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER, 0);
                    }
                    mft.Reset();
                    activates[i]->ShutdownObject();
                }
            }

            for (UINT32 i = 0; i < count; ++i)
            {
                if (activates[i]) activates[i]->Release();
            }
            CoTaskMemFree(activates);
            if (supported) return true;
        }
        return false;
    }

    void DumpBitmap(const wchar_t* name, int width, int height, const std::vector<uint32_t>& pixels)
    {
        const auto dir = std::filesystem::temp_directory_path() / L"FractalMovieDiagnostics";
        std::filesystem::create_directories(dir);
        std::ofstream file(dir / name, std::ios::binary);
        BITMAPFILEHEADER header{}; header.bfType = 0x4D42; header.bfOffBits = sizeof(header) + sizeof(BITMAPINFOHEADER);
        header.bfSize = header.bfOffBits + static_cast<DWORD>(pixels.size() * 4);
        BITMAPINFOHEADER info{}; info.biSize = sizeof(info); info.biWidth = width; info.biHeight = -height;
        info.biPlanes = 1; info.biBitCount = 32;
        file.write(reinterpret_cast<const char*>(&header), sizeof(header)); file.write(reinterpret_cast<const char*>(&info), sizeof(info));
        file.write(reinterpret_cast<const char*>(pixels.data()), static_cast<std::streamsize>(pixels.size() * 4));
    }

    double FilteredPixelError(const std::vector<uint32_t>& a, const std::vector<uint32_t>& b, int width, int height)
    {
        double squared = 0;
        for (int y = 1; y < height - 1; ++y) for (int x = 1; x < width - 1; ++x)
            for (int shift : {0, 8, 16})
            {
                double delta = 0;
                for (int dy = -1; dy <= 1; ++dy) for (int dx = -1; dx <= 1; ++dx)
                {
                    const size_t i = static_cast<size_t>(y + dy) * width + x + dx;
                    delta += static_cast<int>((a[i] >> shift) & 255) - static_cast<int>((b[i] >> shift) & 255);
                }
                squared += delta * delta / 81;
            }
        return std::sqrt(squared / ((width - 2.0) * (height - 2.0) * 3));
    }
}

TEST_CASE(Movie, CameraUsesExactEndpointsAndAnUnchangingIterationBudget)
{
    auto p = SmallMovie(); p.Validate();
    const auto first = p.CameraAt(0), last = p.CameraAt(p.FrameCount() - 1);
    ASSERT_TRUE(first.hpCenterX == p.start.hpCenterX); ASSERT_EQ(p.start.zoom, first.zoom);
    ASSERT_TRUE(last.hpCenterX == p.targetX); ASSERT_TRUE(last.hpCenterY == p.targetY); ASSERT_EQ(p.endZoom, last.zoom);
    std::vector<std::pair<int, FractalConfig>> cameras;
    for (int i : {17, 3, 22, 0, 11})
    {
        const auto camera = p.CameraAt(i);
        ASSERT_EQ(128, camera.maxIterations); ASSERT_EQ(1, camera.renderStride);
        cameras.emplace_back(i, camera);
    }
    for (auto i = cameras.rbegin(); i != cameras.rend(); ++i)
    { const auto camera = p.CameraAt(i->first); ASSERT_TRUE(camera.hpCenterX == i->second.hpCenterX); ASSERT_EQ(i->second.zoom, camera.zoom); }
    ASSERT_NEAR(std::sqrt(p.start.zoom * p.endZoom), p.CameraAt((p.FrameCount() - 1) * .5).zoom, 1e-12);
}

TEST_CASE(Movie, CameraRetainsTinyDisplacementsAtExtremeZoomInBothDirections)
{
    auto p = SmallMovie(); p.endZoom = 1e200; p.targetX = BigFloat(-0.75); p.targetY = BigFloat(0.1);
    const auto penultimate = p.CameraAt(p.FrameCount() - 2);
    ASSERT_FALSE((penultimate.hpCenterY - p.targetY).IsZero());
    ASSERT_EQ(p.targetY.ToDouble(), penultimate.CenterY());
    p.start.SetCenter(p.targetX, p.targetY); p.start.zoom = 1e200; p.endZoom = 1;
    p.targetY = BigFloat(0.2);
    const auto second = p.CameraAt(1);
    ASSERT_FALSE((second.hpCenterY - p.start.hpCenterY).IsZero());
    ASSERT_EQ(p.start.CenterY(), second.CenterY());
}

TEST_CASE(Movie, ResolutionChoicesIncludeEightKAndValidateLimits)
{
    ASSERT_EQ(7680, MovieResolutions.back().width); ASSERT_EQ(4320, MovieResolutions.back().height);
    for (const auto& r : MovieResolutions) for (int fps : MovieFrameRates)
    { auto p = SmallMovie(); p.width = r.width; p.height = r.height; p.fps = fps; p.Validate(); ASSERT_EQ(static_cast<uint32_t>(fps), p.FrameCount()); }
    auto p = SmallMovie(); p.endZoom = std::numeric_limits<double>::infinity();
    bool rejected = false; try { p.Validate(); } catch (const std::invalid_argument&) { rejected = true; } ASSERT_TRUE(rejected);
}

TEST_CASE(Movie, ZoomMotionComputesEndZoomFromDirectionSpeedAndDuration)
{
    auto p = SmallMovie(); p.start.zoom = 3.0; p.seconds = 4;
    p.SetZoomMotion(true, 1.5);
    ASSERT_EQ(3.0 * 64.0, p.endZoom);
    ASSERT_EQ(p.endZoom, p.CameraAt(p.FrameCount() - 1).zoom);

    p.start.zoom = 192.0; p.seconds = 3;
    p.SetZoomMotion(false, 2.0);
    ASSERT_EQ(3.0, p.endZoom);

    ASSERT_EQ(FractalEngine::MaxZoom, MoviePlan::EndZoomForSpeed(1.0, true, MaxMovieZoomSpeed, 3600));
    ASSERT_EQ(FractalEngine::MinZoom, MoviePlan::EndZoomForSpeed(1.0, false, MaxMovieZoomSpeed, 3600));

    for (double badSpeed : {0.0, 0.1, 5.1, std::numeric_limits<double>::quiet_NaN()})
    {
        bool rejected = false;
        try { MoviePlan::EndZoomForSpeed(1.0, true, badSpeed, 10); }
        catch (const std::invalid_argument&) { rejected = true; }
        ASSERT_TRUE(rejected);
    }
}

TEST_CASE(Movie, FixedSamplingIsRepeatableAndIndependentOfRenderBands)
{
    const auto p = SmallMovie(); std::atomic<bool> cancel{};
    const auto first = RenderMovieFrame(p, 4, cancel, {}, 4);
    ASSERT_TRUE(first == RenderMovieFrame(p, 4, cancel, {}, 4));
    const auto whole = RenderMovieFrame(p, 4, cancel, {}, p.height);
    ASSERT_EQ(first.size(), whole.size());
    for (size_t i = 0; i < first.size(); ++i)
        for (int shift : {0, 8, 16}) ASSERT_NEAR((first[i] >> shift) & 255, (whole[i] >> shift) & 255, 1);

    auto deep = SmallMovie(); deep.start.SetCenter(-0.7436438870371587, 0.1318259042053119);
    deep.targetX = deep.start.hpCenterX; deep.targetY = deep.start.hpCenterY;
    deep.start.zoom = 1e15; deep.endZoom = 2e15; deep.start.maxIterations = 600;
    FractalEngine shared;
    const auto deepFrame0 = RenderMovieFrame(deep, 0, cancel, {}, 6, &shared);
    const auto deepFrame1 = RenderMovieFrame(deep, 1, cancel, {}, 6, &shared);
    const auto deepWhole1 = RenderMovieFrame(deep, 1, cancel, {}, deep.height);
    ASSERT_EQ(deepFrame0.size(), deepFrame1.size());
    for (size_t i = 0; i < deepFrame1.size(); ++i)
        for (int shift : {0, 8, 16}) ASSERT_NEAR((deepFrame1[i] >> shift) & 255, (deepWhole1[i] >> shift) & 255, 1);

    cancel = true; ASSERT_TRUE(RenderMovieFrame(p, 4, cancel).empty());
}

TEST_CASE(Movie, AutomaticTargetsAreRepeatableAcrossFrameRatesAndSubframeRequests)
{
    auto p = SmallMovie(); p.autoRetarget = true; p.targetSeed = 101; p.seconds = 3; p.endZoom = 1e6;
    std::atomic<bool> cancel{}; ASSERT_TRUE(p.PrepareAutoTargets(cancel));
    auto other = p; other.fps = 60; other.width = 1280; other.height = 960;
    ASSERT_TRUE(other.PrepareAutoTargets(cancel));
    ASSERT_TRUE(p.CameraAt(0).hpCenterX == p.start.hpCenterX);
    ASSERT_TRUE(p.CameraAt(0).hpCenterY == p.start.hpCenterY);
    ASSERT_EQ(p.endZoom, p.CameraAt(p.FrameCount() - 1).zoom);
    for (double t : {1.0, .25, .75, 0.0, .5, .25})
    {
        const auto a = p.CameraAt((p.FrameCount() - 1) * t);
        const auto b = other.CameraAt((other.FrameCount() - 1) * t);
        ASSERT_TRUE(a.hpCenterX == b.hpCenterX); ASSERT_TRUE(a.hpCenterY == b.hpCenterY);
        ASSERT_EQ(a.zoom, b.zoom); ASSERT_EQ(p.start.maxIterations, a.maxIterations);
    }
    const auto frame = RenderMovieFrame(p, 12.25, cancel, {}, 4);
    ASSERT_TRUE(frame == RenderMovieFrame(p, 12.25, cancel, {}, 4));
    const auto whole = RenderMovieFrame(p, 12.25, cancel, {}, p.height);
    for (size_t i = 0; i < frame.size(); ++i) for (int shift : {0, 8, 16})
        ASSERT_NEAR((frame[i] >> shift) & 255, (whole[i] >> shift) & 255, 1);
}

TEST_CASE(Movie, AutomaticRetargetsPreservePositionAndVelocity)
{
    auto p = SmallMovie(); p.autoRetarget = true; p.targetSeed = 101; p.seconds = 8; p.endZoom = 1e12;
    std::atomic<bool> cancel{}; ASSERT_TRUE(p.PrepareAutoTargets(cancel));
    ASSERT_GT(p.AutoTargets().size(), 1u);
    const double range = std::log(p.endZoom / p.start.zoom), epsilon = 1e-7;
    for (const auto& target : p.AutoTargets())
    {
        if (target.progress == 0) continue;
        const double frame = (p.FrameCount() - 1) * target.progress;
        const double dt = (p.FrameCount() - 1) * epsilon / range;
        const auto at = p.CameraAt(frame), left = p.CameraAt(frame - dt), right = p.CameraAt(frame + dt);
        const double span = 3.0 / at.zoom;
        ASSERT_LT(std::abs((at.hpCenterX - target.x).ToDouble()) / span, 1e-10);
        ASSERT_LT(std::abs((at.hpCenterY - target.y).ToDouble()) / span, 1e-10);
        for (auto values : {std::array<BigFloat, 3>{left.hpCenterX, at.hpCenterX, right.hpCenterX},
            std::array<BigFloat, 3>{left.hpCenterY, at.hpCenterY, right.hpCenterY}})
        {
            const double before = (values[1] - values[0]).ToDouble() / epsilon;
            const double after = (values[2] - values[1]).ToDouble() / epsilon;
            ASSERT_LT(std::abs(before - after) / span, 1e-4);
        }
    }
}

TEST_CASE(Movie, AutomaticTargetsUseLiveInterestChecksAcrossFractalTypes)
{
    std::atomic<bool> cancel{}; FractalEngine engine;
    for (auto type : GetAllFractalTypes())
    {
        auto p = SmallMovie(); p.autoRetarget = true; p.targetSeed = 101; p.start.fractalType = type;
        const auto& overview = GetBookmarks(type).front();
        p.start.SetCenter(overview.centerX, overview.centerY); p.start.zoom = overview.zoom; p.endZoom = p.start.zoom * 100;
        ASSERT_TRUE(p.PrepareAutoTargets(cancel)); ASSERT_FALSE(p.AutoTargets().empty());
        auto probe = p.CameraAt(0); probe.width = 144; probe.height = 108;
        std::vector<float> iterations; engine.Compute(probe, iterations);
        const auto& selected = p.AutoTargets().front();
        ASSERT_FALSE(FractalEngine::ShouldRetargetZoom(probe, iterations, selected.targetX, selected.targetY));
    }
}

TEST_CASE(Movie, AutomaticZoomRetainsDeepCoordinatesAndAvoidsDistantFallbackJumps)
{
    auto p = SmallMovie(); p.autoRetarget = true; p.targetSeed = 101;
    p.start.SetCenter(0.0, 1.0); p.start.zoom = 1e25; p.endZoom = 1e28;
    std::atomic<bool> cancel{}; ASSERT_TRUE(p.PrepareAutoTargets(cancel));
    const auto next = p.CameraAt(5.25);
    ASSERT_EQ(p.start.CenterY(), next.CenterY());
    ASSERT_FALSE((next.hpCenterY - p.start.hpCenterY).IsZero());
    ASSERT_LT(std::abs((next.hpCenterY - p.start.hpCenterY).ToDouble()), 3.0 / p.start.zoom);

    p.start.SetCenter(0.0, 0.0); p.start.zoom = 1e25;
    ASSERT_TRUE(p.PrepareAutoTargets(cancel));
    const auto last = p.CameraAt(p.FrameCount() - 1);
    ASSERT_TRUE(last.hpCenterX == p.start.hpCenterX); ASSERT_TRUE(last.hpCenterY == p.start.hpCenterY);
}

TEST_CASE(Movie, AutomaticTargetPlanningIsCancelableAndRequiresZoomIn)
{
    auto p = SmallMovie(); p.autoRetarget = true;
    std::atomic<bool> cancel{true}; ASSERT_FALSE(p.PrepareAutoTargets(cancel)); ASSERT_TRUE(p.AutoTargets().empty());
    cancel = false; p.endZoom = p.start.zoom;
    bool rejected = false; try { p.PrepareAutoTargets(cancel); } catch (const std::invalid_argument&) { rejected = true; }
    ASSERT_TRUE(rejected);
}

TEST_CASE(Movie, SupersamplingRetainsDeepSubpixelBoundaries)
{
    auto p = SmallMovie(); p.width = 8; p.height = 4; p.start.SetCenter(1.0, 0.0);
    p.start.juliaSet = true; p.start.juliaX = BigFloat(0.0); p.start.juliaY = BigFloat(0.0);
    p.start.zoom = 1e25; p.endZoom = 2e25; p.targetX = BigFloat(1.0); p.targetY = BigFloat(0.0);
    p.start.maxIterations = 300;
    std::atomic<bool> cancel{}; const auto pixels = RenderMovieFrame(p, 0, cancel, {}, 2);
    for (int y = 0; y < p.height; ++y)
        for (int x = 0; x < p.width; ++x)
            ASSERT_EQ(x < p.width / 2, pixels[y * p.width + x] == p.palette.interiorColor);
}

TEST_CASE(Movie, Mp4SampleTablesPreserveFramesAndTiming)
{
    File file;
    const std::vector<uint32_t> red(32 * 24, 0xFFFF2020), blue(32 * 24, 0xFF2020FF);
    { MovieWriter writer(file.path.wstring(), 32, 24, 24); writer.WriteFrame(red); writer.WriteFrame(blue); writer.WriteFrame(red); writer.Finish(); }
    const auto bytes = Read(file.path);
    ASSERT_GE(bytes.size(), 8u);
    ASSERT_TRUE(std::memcmp(bytes.data() + 4, "ftyp", 4) == 0);
    const auto media = U32(bytes, 0);
    ASSERT_EQ(1u, U32(bytes, media)); // 64-bit mdat size, even for small movies.
    ASSERT_TRUE(std::memcmp(bytes.data() + media + 4, "mdat", 4) == 0);
    const auto sizes = std::search(bytes.begin(), bytes.end(), "stsz", "stsz" + 4);
    ASSERT_TRUE(sizes != bytes.end()); const auto sizesAt = static_cast<size_t>(sizes - bytes.begin());
    ASSERT_EQ(3u, U32(bytes, sizesAt + 12));
    const auto table = std::search(bytes.begin(), bytes.end(), "co64", "co64" + 4);
    ASSERT_TRUE(table != bytes.end()); const auto at = static_cast<size_t>(table - bytes.begin());
    ASSERT_EQ(3u, U32(bytes, at + 8));
    for (int i = 0; i < 3; ++i)
    {
        const uint32_t sampleBytes = U32(bytes, sizesAt + 16 + i * 4);
        const uint64_t offset = (static_cast<uint64_t>(U32(bytes, at + 12 + i * 8)) << 32) | U32(bytes, at + 16 + i * 8);
        ASSERT_GT(sampleBytes, 4u);
        size_t pos = static_cast<size_t>(offset);
        const size_t end = pos + sampleBytes;
        ASSERT_LE(end, bytes.size());
        while (pos < end)
        {
            ASSERT_LE(pos + 4, end);
            const uint32_t nalBytes = U32(bytes, pos);
            ASSERT_GT(nalBytes, 0u);
            pos += 4 + static_cast<size_t>(nalBytes);
        }
        ASSERT_EQ(end, pos);
    }
    // Independent Windows media reader verifies frame count, timing, and decodability.
    ScopedComMf comMf;
    {
        ComPtr<IMFSourceReader> reader;
        ComPtr<IMFAttributes> attributes; MFCreateAttributes(&attributes, 1);
        attributes->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
        ASSERT_TRUE(SUCCEEDED(MFCreateSourceReaderFromURL(file.path.c_str(), attributes.Get(), &reader)));
        const DWORD videoStream = static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM);
        int frames = 0;
        for (;;)
        {
            DWORD flags{}; LONGLONG timestamp{}; ComPtr<IMFSample> sample;
            ASSERT_TRUE(SUCCEEDED(reader->ReadSample(videoStream, 0, nullptr, &flags, &timestamp, &sample)));
            if (sample)
            {
                ASSERT_NEAR(frames * 10000000.0 / 24, timestamp, 2);
                ++frames;
            }
            if (flags & MF_SOURCE_READERF_ENDOFSTREAM) break;
        }
        ASSERT_EQ(3, frames);
    }
}

TEST_CASE(Movie, PlaybackPreservesFractalGeometryAndColors)
{
    auto p = SmallMovie(); p.width = 320; p.height = 180;
    p.start.SetCenter(-0.75, 0.12); // Asymmetry also catches flipped or shifted decoded rows.
    p.targetX = p.start.hpCenterX; p.targetY = p.start.hpCenterY; p.endZoom = p.start.zoom;
    std::atomic<bool> cancel{}; const auto expected = RenderMovieFrame(p, 0, cancel);
    File file; { MovieWriter writer(file.path.wstring(), p.width, p.height, p.fps); writer.WriteFrame(expected); writer.Finish(); }
    const auto playback = DecodePlayerFrame(file.path, p.width, p.height);
    const double error = FilteredPixelError(expected, playback, p.width, p.height);
    if (error >= 5.0)
    {
        DumpBitmap(L"expected.bmp", p.width, p.height, expected);
        DumpBitmap(L"playback.bmp", p.width, p.height, playback);
    }
    // 4:2:0 averages neighboring chroma samples. Compare the image after a small
    // footprint filter so normal color-edge reconstruction is allowed, while broad
    // ghost shapes, hue/range errors, and displaced fractal geometry still fail.
    ASSERT_LT(error, 5.0);

    if (HasHevcEncoderMft(p.width, p.height, p.fps))
    {
        File hevcFile;
        {
            MovieWriter writer(hevcFile.path.wstring(), p.width, p.height, p.fps, MovieCodec::Hevc);
            ASSERT_TRUE(writer.ActiveCodec() == MovieCodec::Hevc);
            writer.WriteFrame(expected);
            writer.Finish();
        }
        const auto hevcPlayback = DecodePlayerFrame(hevcFile.path, p.width, p.height);
        ASSERT_LT(FilteredPixelError(expected, hevcPlayback, p.width, p.height), 5.0);
    }
    else
    {
        std::cout << "             [ SKIP     ] No HEVC encoder MFT supports " << p.width << "x" << p.height << "@" << p.fps
                  << " on this host; skipping strict HEVC playback assertion.\n";
    }
}

TEST_CASE(Movie, PlaybackPreservesColorPatchesThroughEightK)
{
    const std::array<uint32_t, 8> colors{0xFF000000, 0xFFFFFFFF, 0xFFFF2020, 0xFF20FF20,
        0xFF2020FF, 0xFF808080, 0xFF65A0D0, 0xFFCE5448};
    for (const auto& resolution : MovieResolutions)
    {
        const int width = resolution.width, height = resolution.height;
        std::vector<uint32_t> expected(static_cast<size_t>(width) * height);
        for (int y = 0; y < height; ++y) for (int x = 0; x < width; ++x)
            expected[static_cast<size_t>(y) * width + x] = colors[(x * 8 / width + (y >= height / 2 ? 4 : 0)) % 8];
        File file; { MovieWriter writer(file.path.wstring(), width, height, 30); writer.WriteFrame(expected); writer.Finish(); }
        const auto bytes = Read(file.path);
        const auto colorBox = std::search(bytes.begin(), bytes.end(), "colrnclx", "colrnclx" + 8);
        ASSERT_TRUE(colorBox != bytes.end());
        const auto colorAt = static_cast<size_t>(colorBox - bytes.begin());
        ASSERT_LE(colorAt + 15, bytes.size());
        ASSERT_EQ(1, bytes[colorAt + 9]); // BT.709/sRGB primaries.
        ASSERT_EQ(13, bytes[colorAt + 11]); // sRGB transfer function.
        ASSERT_EQ(1, bytes[colorAt + 13]); // BT.709 YCbCr matrix.
        ASSERT_EQ(0x80, bytes[colorAt + 14]); // Full range, including true black/white.
        const auto playback = DecodePlayerFrame(file.path, width, height);
        for (int y : {height / 4, 3 * height / 4}) for (int patch = 0; patch < 8; ++patch)
        {
            const size_t i = static_cast<size_t>(y) * width + (2 * patch + 1) * width / 16;
            for (int shift : {0, 8, 16}) ASSERT_NEAR((expected[i] >> shift) & 255, (playback[i] >> shift) & 255, 4);
        }
    }
}

TEST_CASE(Movie, VideoWriterSupportsBothCodecsAndEightKFrames)
{
    const std::array<uint32_t, 8> colors{0xFF000000, 0xFFFFFFFF, 0xFFFF2020, 0xFF20FF20,
        0xFF2020FF, 0xFF808080, 0xFF65A0D0, 0xFFCE5448};
    std::vector<uint32_t> hdExpected(static_cast<size_t>(1920) * 1080);
    for (int y = 0; y < 1080; ++y) for (int x = 0; x < 1920; ++x)
        hdExpected[static_cast<size_t>(y) * 1920 + x] = colors[(x * 8 / 1920 + (y >= 540 ? 4 : 0)) % 8];

    const bool hasHevc1080pMft = HasHevcEncoderMft(1920, 1080, 30);
    for (MovieCodec codec : {MovieCodec::H264, MovieCodec::Hevc})
    {
        if (codec == MovieCodec::Hevc && !hasHevc1080pMft)
        {
            std::cout << "             [ SKIP     ] No HEVC encoder MFT supports 1920x1080@30 on this host; skipping strict 1080p HEVC check.\n";
            continue;
        }
        File hdFile;
        MovieCodec active = codec;
        {
            MovieWriter writer(hdFile.path.wstring(), 1920, 1080, 30, codec);
            active = writer.ActiveCodec();
            ASSERT_TRUE(active == codec);
            writer.WriteFrame(hdExpected);
            writer.Finish();
        }
        const auto hdBytes = Read(hdFile.path);
        const char* configTag = (active == MovieCodec::Hevc) ? "hvcC" : "avcC";
        ASSERT_TRUE(std::search(hdBytes.begin(), hdBytes.end(), configTag, configTag + 4) != hdBytes.end());
        const auto playback = DecodePlayerFrame(hdFile.path, 1920, 1080);
        for (int y : {270, 810}) for (int patch = 0; patch < 8; ++patch)
        {
            const size_t i = static_cast<size_t>(y) * 1920 + (2 * patch + 1) * 1920 / 16;
            for (int shift : {0, 8, 16}) ASSERT_NEAR((hdExpected[i] >> shift) & 255, (playback[i] >> shift) & 255, 4);
        }
    }

    const bool hasHevc8kMft = HasHevcEncoderMft(7680, 4320, 60);
    File file; std::vector<uint32_t> pixels(static_cast<size_t>(7680) * 4320, 0xFF27496D);
    MovieCodec eightKActive = MovieCodec::Hevc;
    {
        MovieWriter writer(file.path.wstring(), 7680, 4320, 60, MovieCodec::Hevc);
        eightKActive = writer.ActiveCodec();
        if (hasHevc8kMft)
        {
            ASSERT_TRUE(eightKActive == MovieCodec::Hevc);
        }
        else if (eightKActive != MovieCodec::Hevc)
        {
            std::cout << "             [ SKIP     ] No HEVC encoder MFT supports 7680x4320@60 on this host; 8K frame fell back to H.264.\n";
        }
        writer.WriteFrame(pixels);
        writer.Finish();
    }
    const auto eightKBytes = Read(file.path);
    const char* eightKConfigTag = (eightKActive == MovieCodec::Hevc) ? "hvcC" : "avcC";
    ASSERT_TRUE(std::search(eightKBytes.begin(), eightKBytes.end(), eightKConfigTag, eightKConfigTag + 4) != eightKBytes.end());
    ScopedComMf comMf;
    {
        ComPtr<IMFSourceReader> reader;
        ComPtr<IMFAttributes> attributes; MFCreateAttributes(&attributes, 1);
        attributes->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
        ASSERT_TRUE(SUCCEEDED(MFCreateSourceReaderFromURL(file.path.c_str(), attributes.Get(), &reader)));
        const DWORD videoStream = static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM);
        ComPtr<IMFMediaType> mediaType;
        ASSERT_TRUE(SUCCEEDED(reader->GetCurrentMediaType(videoStream, &mediaType)));
        UINT32 width{}, height{};
        ASSERT_TRUE(SUCCEEDED(MFGetAttributeSize(mediaType.Get(), MF_MT_FRAME_SIZE, &width, &height)));
        ASSERT_EQ(7680u, width); ASSERT_EQ(4320u, height);
        DWORD flags{}; LONGLONG timestamp{}; ComPtr<IMFSample> sample;
        ASSERT_TRUE(SUCCEEDED(reader->ReadSample(videoStream, 0, nullptr, &flags, &timestamp, &sample)));
        ASSERT_TRUE(sample != nullptr);
    }
}

TEST_CASE(Movie, FullEightKRenderAndPreviewPreserveUniformRegions)
{
    auto p = SmallMovie(); p.width = 7680; p.height = 4320;
    p.start.SetCenter(0.0, 0.0); p.start.zoom = 10000; p.endZoom = 10000;
    p.targetX = BigFloat(0.0); p.targetY = BigFloat(0.0); p.motionSmoothing = true;
    p.palette.interiorColor = 0xFF224466u; // Non-black interior verifies channel order & box-filter rounding
    std::atomic<bool> cancel{}; float completed = 0;
    const auto pixels = RenderMovieFrame(p, 0, cancel, [&](float progress)
    { ASSERT_GE(progress, completed); completed = progress; });
    ASSERT_EQ(static_cast<size_t>(7680) * 4320, pixels.size()); ASSERT_EQ(1.0f, completed);
    ASSERT_TRUE(std::all_of(pixels.begin(), pixels.end(), [&](auto color) { return color == p.palette.interiorColor; }));
    const auto preview = MakeMoviePreview(pixels, p.width, p.height, 1);
    ASSERT_EQ(960, preview.width); ASSERT_EQ(540, preview.height);
    ASSERT_TRUE(std::all_of(preview.pixels.begin(), preview.pixels.end(), [&](auto color) { return color == p.palette.interiorColor; }));
}

TEST_CASE(Movie, BackgroundExportReportsFootageAndPublishesTheLastPreview)
{
    File file; const auto p = SmallMovie(); MovieExporter exporter(p, file.path.wstring()); WaitFor(exporter);
    const auto status = exporter.Progress(); ASSERT_TRUE(status.error.empty()); ASSERT_FALSE(status.canceled);
    ASSERT_EQ(p.FrameCount(), status.completed);
    ASSERT_GT(status.elapsedSeconds, 0.0);
    std::this_thread::sleep_for(std::chrono::milliseconds(15));
    ASSERT_EQ(status.elapsedSeconds, exporter.Progress().elapsedSeconds);
    const auto preview = exporter.TakePreview(); ASSERT_TRUE(preview.has_value()); ASSERT_EQ(p.FrameCount(), preview->frame);
    ASSERT_FALSE(Read(file.path).empty());
}

TEST_CASE(Movie, BackgroundExportPreparesAutomaticTargets)
{
    File file; auto p = SmallMovie(); p.autoRetarget = true;
    MovieExporter exporter(p, file.path.wstring()); WaitFor(exporter);
    const auto status = exporter.Progress(); ASSERT_TRUE(status.error.empty()); ASSERT_FALSE(status.canceled);
    ASSERT_FALSE(status.planning); ASSERT_EQ(p.FrameCount(), status.completed);
    ASSERT_TRUE(exporter.TakePreview().has_value()); ASSERT_FALSE(Read(file.path).empty());
}

TEST_CASE(Movie, CancelPreservesAnExistingDestination)
{
    for (bool automatic : {false, true})
    {
        File file; { std::ofstream stream(file.path); stream << "original"; }
        auto p = SmallMovie(); p.width = 1920; p.height = 1080; p.start.maxIterations = 10000; p.autoRetarget = automatic;
        MovieExporter exporter(p, file.path.wstring()); exporter.Cancel(); WaitFor(exporter);
        ASSERT_TRUE(exporter.Progress().canceled); ASSERT_FALSE(exporter.Progress().planning);
        const auto bytes = Read(file.path); ASSERT_EQ(std::string("original"), std::string(bytes.begin(), bytes.end()));
    }
}

TEST_CASE(Movie, CameraScalesIterationsPerFrameWhenAutoScaleEnabled)
{
    auto p = SmallMovie();
    p.start.zoom = 10.0;
    p.endZoom = 1e60;
    p.autoScaleIterations = true;
    p.baseIterations = 300;
    p.Validate();

    const auto cFirst = p.CameraAt(0);
    const auto cMid = p.CameraAt((p.FrameCount() - 1) * 0.5);
    const auto cLast = p.CameraAt(p.FrameCount() - 1);

    ASSERT_EQ(FractalEngine::RecommendMaxIterations(cFirst.zoom, cFirst.fractalType, 300), cFirst.maxIterations);
    ASSERT_EQ(FractalEngine::RecommendMaxIterations(cMid.zoom, cMid.fractalType, 300), cMid.maxIterations);
    ASSERT_EQ(FractalEngine::RecommendMaxIterations(cLast.zoom, cLast.fractalType, 300), cLast.maxIterations);
    ASSERT_LT(cFirst.maxIterations, cMid.maxIterations);
    ASSERT_LT(cMid.maxIterations, cLast.maxIterations);
}

TEST_CASE(Movie, MovieHintReusesDeepReferenceAcrossLimbBoundaries)
{
    DeepReferenceCache cache;
    const BigFloat anchorX(0.0);
    const BigFloat anchorY(1.0);
    cache.SetMovieHint(1e60, &anchorX, &anchorY);

    FractalConfig cfg;
    cfg.width = 64;
    cfg.height = 48;
    cfg.zoom = 1e14;
    cfg.maxIterations = 600;
    cfg.SetCenter(anchorX + BigFloat(0.2 * 3.0 / cfg.zoom), anchorY);

    DeepReferenceState s0{};
    ASSERT_TRUE(cache.Ensure(cfg, cfg.hpCenterX, cfg.hpCenterY, ExecutionMode::Gpu, s0));
    const uint64_t initialVersion = s0.orbitVersion;
    ASSERT_GE(s0.refLen, 600);

    // Zoom across multiple 32-bit limb boundaries while maxIterations ramps up within extension cushion
    cfg.zoom = 1e35;
    cfg.maxIterations = 700;
    cfg.SetCenter(anchorX, anchorY);
    DeepReferenceState s1{};
    ASSERT_TRUE(cache.Ensure(cfg, cfg.hpCenterX, cfg.hpCenterY, ExecutionMode::Gpu, s1));
    ASSERT_EQ(initialVersion, s1.orbitVersion);
    ASSERT_EQ(s0.refLen, s1.refLen);
}

TEST_CASE(Movie, VideoBitstreamMalformedSpsFallsBackSafely)
{
    // Truncated / all-zero H.264 and HEVC SPS payloads must return original bytes without UB or hang.
    const std::vector<uint8_t> shortH264 = { 0x67, 0x64, 0x00, 0x1F };
    ASSERT_TRUE(detail::PatchH264Sps(shortH264.data(), shortH264.size(), 64, 64) == shortH264);

    const std::vector<uint8_t> zeroH264(16, 0x00);
    ASSERT_TRUE(detail::PatchH264Sps(zeroH264.data(), zeroH264.size(), 64, 64) == zeroH264);

    const std::vector<uint8_t> shortHevc = { 0x42, 0x01, 0x01 };
    ASSERT_TRUE(detail::PatchHevcSps(shortHevc.data(), shortHevc.size(), 64, 64) == shortHevc);

    const std::vector<uint8_t> zeroHevc(24, 0x00);
    ASSERT_TRUE(detail::PatchHevcSps(zeroHevc.data(), zeroHevc.size(), 64, 64) == zeroHevc);

    // Crafted H.264 High profile (100) with sps_id=0 (1) and chroma_format_idc=4 (00101) -> byte 4 = 0b10010100 = 0x94.
    const std::vector<uint8_t> badChromaH264 = { 0x67, 100, 0x00, 0x28, 0x94, 0x28, 0x00, 0x00 };
    ASSERT_TRUE(detail::PatchH264Sps(badChromaH264.data(), badChromaH264.size(), 64, 64) == badChromaH264);
}

TEST_CASE(Movie, ConvertBgraToNv12IgnoresInvalidDimensionsAndNullBuffers)
{
    std::vector<uint32_t> bgra(16, 0xFF804020);
    std::vector<uint8_t> nv12(32, 0x5A);
    const auto untouched = nv12;

    detail::ConvertBgraToNv12FullRangeBT709(nullptr, 4, 4, nv12.data(), 4, 4);
    ASSERT_TRUE(nv12 == untouched);

    detail::ConvertBgraToNv12FullRangeBT709(bgra.data(), 4, 4, nullptr, 4, 4);

    // Odd coded dimensions or non-positive dimensions must be rejected without writing out of bounds.
    detail::ConvertBgraToNv12FullRangeBT709(bgra.data(), 4, 4, nv12.data(), 3, 4);
    ASSERT_TRUE(nv12 == untouched);

    detail::ConvertBgraToNv12FullRangeBT709(bgra.data(), 4, 4, nv12.data(), 4, 3);
    ASSERT_TRUE(nv12 == untouched);

    detail::ConvertBgraToNv12FullRangeBT709(bgra.data(), 0, 4, nv12.data(), 4, 4);
    ASSERT_TRUE(nv12 == untouched);

    detail::ConvertBgraToNv12FullRangeBT709(bgra.data(), 4, 4, nv12.data(), 0, 4);
    ASSERT_TRUE(nv12 == untouched);
}

TEST_CASE(Movie, ZoomPyramidPlansZoomInZoomOutAndBreakEven)
{
    // 1. Zoom-in movie (4s @ 30fps = 120 frames, 6 octaves -> 20 frames/octave) enables pyramid with strong savings.
    MoviePlan zoomIn = SmallMovie();
    zoomIn.width = 160; zoomIn.height = 120;
    zoomIn.fps = 30; zoomIn.seconds = 4;
    zoomIn.start.zoom = 1.0; zoomIn.endZoom = 64.0;
    zoomIn.start.SetCenter(-0.7436438870371587, 0.1318259042053119);
    zoomIn.targetX = zoomIn.start.hpCenterX;
    zoomIn.targetY = zoomIn.start.hpCenterY;
    zoomIn.motionSmoothing = true;

    const auto inPlan = PlanZoomKeyframes(zoomIn);
    ASSERT_TRUE(inPlan.enabled);
    ASSERT_TRUE(inPlan.zoomIn);
    ASSERT_GT(inPlan.keyframes.size(), 2u);
    ASSERT_EQ(zoomIn.FrameCount(), static_cast<uint32_t>(inPlan.frames.size()));
    ASSERT_LT(inPlan.estimatedKeyframePixels * 3, inPlan.directPixels);

    // Every frame must be covered by its primary (and optional crossfade secondary) keyframe without upscaling.
    for (uint32_t f = 0; f < zoomIn.FrameCount(); ++f)
    {
        const auto& a = inPlan.frames[f];
        ASSERT_GE(a.primaryKeyframe, 0);
        const auto cam = zoomIn.CameraAt(static_cast<double>(f));
        ASSERT_TRUE(KeyframeCoversCamera(inPlan.keyframes[a.primaryKeyframe].camera, cam, 2.5, 0.999));
        if (a.secondaryKeyframe >= 0)
        {
            ASSERT_EQ(a.primaryKeyframe + 1, a.secondaryKeyframe);
            ASSERT_GT(a.blendWeight, 0.0f);
            ASSERT_LT(a.blendWeight, 1.0f);
            ASSERT_TRUE(KeyframeCoversCamera(inPlan.keyframes[a.secondaryKeyframe].camera, cam, 2.5, 0.999));
        }
    }

    // 2. Zoom-out movie reverses ordering (deepest keyframe first) and enables concentric inner reuse.
    MoviePlan zoomOut = zoomIn;
    zoomOut.start.zoom = 64.0; zoomOut.endZoom = 1.0;
    const auto outPlan = PlanZoomKeyframes(zoomOut);
    ASSERT_TRUE(outPlan.enabled);
    ASSERT_FALSE(outPlan.zoomIn);
    ASSERT_GT(outPlan.keyframes.size(), 2u);
    ASSERT_GT(outPlan.keyframes.front().camera.zoom, outPlan.keyframes.back().camera.zoom);
    const auto innerZoomOut = ComputeInnerSkipRect(outPlan.keyframes[1].camera, outPlan.keyframes[0].camera);
    ASSERT_TRUE(innerZoomOut.valid);

    // 3. Static or sub-octave movie cleanly disables pyramid via break-even check.
    MoviePlan tiny = SmallMovie();
    tiny.start.zoom = 1.0; tiny.endZoom = 1.3;
    ASSERT_FALSE(PlanZoomKeyframes(tiny).enabled);

    // 4. Deep-zoom movie (1e150 -> 1e154) avoids double overflow in transforms and inner-rect calculation.
    MoviePlan deep = zoomIn;
    deep.start.zoom = 1e150; deep.endZoom = 1e154;
    const auto deepPlan = PlanZoomKeyframes(deep);
    ASSERT_TRUE(deepPlan.enabled);
    ASSERT_GT(deepPlan.keyframes.size(), 2u);
    const auto deepInner = ComputeInnerSkipRect(deepPlan.keyframes[0].camera, deepPlan.keyframes[1].camera);
    ASSERT_TRUE(deepInner.valid);
}

TEST_CASE(Movie, ZoomPyramidResampleMatchesDirectRender)
{
    MoviePlan p = SmallMovie();
    p.width = 128; p.height = 96;
    p.fps = 30; p.seconds = 4;
    p.start.SetCenter(-0.75, 0.12);
    p.targetX = p.start.hpCenterX; p.targetY = p.start.hpCenterY;
    p.start.zoom = 2.0; p.endZoom = 32.0;
    p.start.maxIterations = 250;
    p.motionSmoothing = false;

    const auto pyramid = PlanZoomKeyframes(p);
    ASSERT_TRUE(pyramid.enabled);
    ASSERT_GE(pyramid.keyframes.size(), 2u);

    std::atomic<bool> cancel{};
    FractalEngine engine(ExecutionMode::Automatic);
    const auto kf0Pixels = RenderMovieKeyframe(p, pyramid.keyframes[0].camera, nullptr, cancel, {}, 64, &engine);
    const auto kf1Pixels = RenderMovieKeyframe(p, pyramid.keyframes[1].camera, nullptr, cancel, {}, 64, &engine);
    ASSERT_FALSE(kf0Pixels.empty());
    ASSERT_FALSE(kf1Pixels.empty());

    // Compare resampled frame inside keyframe 0 against direct RenderMovieFrame.
    const uint32_t testFrame = (pyramid.keyframes[0].firstFrame + pyramid.keyframes[0].lastFrame) / 2;
    const auto direct = RenderMovieFrame(p, testFrame, cancel, {}, 64, &engine);
    std::vector<uint32_t> resampled;
    ResampleKeyframeFrame(
        kf0Pixels, pyramid.keyframes[0].camera,
        nullptr, nullptr, 0.0f,
        p.CameraAt(testFrame), nullptr,
        resampled, cancel);
    ASSERT_EQ(direct.size(), resampled.size());
    for (uint32_t px : resampled) ASSERT_EQ(0xFFu, (px >> 24) & 0xFFu);
    ASSERT_LT(FilteredPixelError(direct, resampled, p.width, p.height), 7.0);

    // Crossfade frame on the overlap between keyframe 0 and keyframe 1 must also match closely.
    const uint32_t ovFrame = pyramid.keyframes[1].firstFrame;
    const auto directOv = RenderMovieFrame(p, ovFrame, cancel, {}, 64, &engine);
    std::vector<uint32_t> blended;
    ResampleKeyframeFrame(
        kf0Pixels, pyramid.keyframes[0].camera,
        &kf1Pixels, &pyramid.keyframes[1].camera, 0.5f,
        p.CameraAt(ovFrame), nullptr,
        blended, cancel);
    ASSERT_LT(FilteredPixelError(directOv, blended, p.width, p.height), 7.0);

    // Fused shutter-blur resampling path also produces finite opaque pixels matching direct motion-smoothed render.
    p.motionSmoothing = true;
    const auto directShutter = RenderMovieFrame(p, testFrame, cancel, {}, 64, &engine);
    GpuMovieShutterParams shutter{};
    shutter.tapCount = 7;
    constexpr std::array<double, 7> kTapOffsets{ -0.25, -1.0 / 6.0, -1.0 / 12.0, 0.0, 1.0 / 12.0, 1.0 / 6.0, 0.25 };
    const auto cam0 = p.CameraAt(testFrame);
    const BigFloat invStep0(cam0.zoom * (static_cast<double>(p.width) / 3.0));
    for (size_t k = 0; k < 7; ++k)
    {
        const auto camTau = p.CameraAt(static_cast<double>(testFrame) + kTapOffsets[k]);
        shutter.shiftX[k] = static_cast<float>((camTau.hpCenterX - cam0.hpCenterX).Mul(invStep0).ToDouble());
        shutter.shiftY[k] = static_cast<float>(-(camTau.hpCenterY - cam0.hpCenterY).Mul(invStep0).ToDouble());
        shutter.scale[k] = static_cast<float>(cam0.zoom / camTau.zoom);
    }
    std::vector<uint32_t> resampledShutter;
    ResampleKeyframeFrame(
        kf0Pixels, pyramid.keyframes[0].camera,
        nullptr, nullptr, 0.0f,
        cam0, &shutter,
        resampledShutter, cancel);
    ASSERT_EQ(directShutter.size(), resampledShutter.size());
    ASSERT_LT(FilteredPixelError(directShutter, resampledShutter, p.width, p.height), 7.0);
}

TEST_CASE(Movie, ZoomPyramidFourStripInnerReuseMatchesFullKeyframe)
{
    for (double baseZoom : { 2.0, 1e20 })
    {
        MoviePlan p = SmallMovie();
        p.width = 96; p.height = 72;
        p.fps = 30; p.seconds = 4;
        p.start.SetCenter(-0.7436438870371587, 0.1318259042053119);
        p.targetX = p.start.hpCenterX; p.targetY = p.start.hpCenterY;
        p.start.zoom = baseZoom; p.endZoom = baseZoom * 16.0;
        p.start.maxIterations = (baseZoom > 1e10) ? 500 : 250;
        p.motionSmoothing = false;
        p.useGpu = false; // Explicitly exercise the 4-strip CPU skip-rect path even on GPU hosts

        const auto pyramid = PlanZoomKeyframes(p);
        ASSERT_TRUE(pyramid.enabled);
        ASSERT_GE(pyramid.keyframes.size(), 2u);

        const auto& outerKf = pyramid.keyframes[0].camera;
        const auto& innerKf = pyramid.keyframes[1].camera;
        const auto innerRect = ComputeInnerSkipRect(outerKf, innerKf);
        ASSERT_TRUE(innerRect.valid);

        std::atomic<bool> cancel{};
        FractalEngine engine(ExecutionMode::Automatic);
        const auto fullOuter = RenderMovieKeyframe(p, outerKf, nullptr, cancel, {}, 64, &engine);
        const auto innerPixels = RenderMovieKeyframe(p, innerKf, nullptr, cancel, {}, 64, &engine);
        auto strippedOuter = RenderMovieKeyframe(p, outerKf, &innerRect, cancel, {}, 64, &engine);
        ASSERT_EQ(fullOuter.size(), strippedOuter.size());
        // Verify the skipped inner rectangle was genuinely left unrendered (0u) before compositing
        for (int y = innerRect.y0; y < innerRect.y1; ++y)
        {
            for (int x = innerRect.x0; x < innerRect.x1; ++x)
            {
                ASSERT_EQ(0u, strippedOuter[static_cast<size_t>(y) * outerKf.width + x]);
            }
        }
        CompositeInnerKeyframe(strippedOuter, outerKf, innerPixels, innerKf, innerRect, cancel);

        ASSERT_EQ(fullOuter.size(), strippedOuter.size());
        // Outside the blend rectangle, the 4-strip render uses identical halos and must closely match fullOuter.
        double outerMaxDiff = 0.0;
        for (int y = 0; y < outerKf.height; ++y)
        {
            for (int x = 0; x < outerKf.width; ++x)
            {
                if (x >= innerRect.blendX0 && x < innerRect.blendX1 &&
                    y >= innerRect.blendY0 && y < innerRect.blendY1)
                    continue;
                const size_t i = static_cast<size_t>(y) * outerKf.width + x;
                for (int shift : { 0, 8, 16 })
                {
                    outerMaxDiff = std::max(outerMaxDiff,
                        std::abs(static_cast<double>((fullOuter[i] >> shift) & 255) -
                                 static_cast<double>((strippedOuter[i] >> shift) & 255)));
                }
            }
        }
        ASSERT_LE(outerMaxDiff, 2.0);
        // Across the entire keyframe (including inner reuse and feathered seam), visual error must stay tiny.
        ASSERT_LT(FilteredPixelError(fullOuter, strippedOuter, outerKf.width, outerKf.height), 4.5);
    }
}

TEST_CASE(Movie, ZoomPyramidEndToEndExportZoomInAndZoomOut)
{
    for (bool zoomIn : { true, false })
    {
        File file;
        MoviePlan p = SmallMovie();
        p.width = 160; p.height = 96;
        p.fps = 30; p.seconds = 3; // 90 frames across 4 octaves -> pyramid enabled
        p.start.SetCenter(-0.75, 0.12);
        p.targetX = p.start.hpCenterX; p.targetY = p.start.hpCenterY;
        p.start.zoom = zoomIn ? 1.0 : 16.0;
        p.endZoom = zoomIn ? 16.0 : 1.0;
        p.start.maxIterations = 200;
        p.motionSmoothing = true;

        ASSERT_TRUE(PlanZoomKeyframes(p).enabled);

        MovieExporter exporter(p, file.path.wstring());
        WaitFor(exporter);
        const auto status = exporter.Progress();
        ASSERT_TRUE(status.error.empty());
        ASSERT_FALSE(status.canceled);
        ASSERT_EQ(p.FrameCount(), status.completed);
        ASSERT_TRUE(exporter.TakePreview().has_value());
        ASSERT_FALSE(Read(file.path).empty());

        std::atomic<bool> cancel{};
        const auto expectedFirst = RenderMovieFrame(p, 0, cancel);
        const auto decodedFirst = DecodePlayerFrame(file.path, p.width, p.height);
        ASSERT_LT(FilteredPixelError(expectedFirst, decodedFirst, p.width, p.height), 9.0);
    }
}

TEST_CASE(Movie, PaletteFlowAdvancesPhaseDisablesZoomPyramidAndRendersPerFrame)
{
    MoviePlan p = SmallMovie();
    p.width = 64; p.height = 48;
    p.fps = 30; p.seconds = 4;
    p.start.SetCenter(-0.75, 0.12);
    p.targetX = p.start.hpCenterX; p.targetY = p.start.hpCenterY;
    p.start.zoom = 1.0; p.endZoom = 16.0;
    p.palette.phaseOffset = 0.25f;
    p.cycleSpeed = 0.0f;
    p.Validate();
    ASSERT_NEAR(0.25f, p.PhaseAt(0.0), 1e-6f);
    ASSERT_NEAR(0.25f, p.PhaseAt(15.0), 1e-6f);
    ASSERT_TRUE(PlanZoomKeyframes(p).enabled);

    // Positive & negative speeds advance phase smoothly per frame and bypass zoom pyramid.
    p.cycleSpeed = 0.5f;
    p.Validate();
    ASSERT_NEAR(0.25f, p.PhaseAt(0.0), 1e-6f);
    ASSERT_NEAR(0.50f, p.PhaseAt(15.0), 1e-6f);
    ASSERT_NEAR(0.75f, p.PhaseAt(30.0), 1e-6f);
    ASSERT_FALSE(PlanZoomKeyframes(p).enabled);

    p.cycleSpeed = -1.0f;
    p.Validate();
    ASSERT_NEAR(0.75f, p.PhaseAt(15.0), 1e-6f);
    ASSERT_FALSE(PlanZoomKeyframes(p).enabled);

    // DistanceEstimate depends on per-frame zoom scale and must bypass the zoom pyramid to avoid keyframe seams.
    {
        MoviePlan demPlan = p;
        demPlan.cycleSpeed = 0.0f;
        demPlan.start.coloringMode = ColoringMode::DistanceEstimate;
        demPlan.Validate();
        ASSERT_FALSE(PlanZoomKeyframes(demPlan).enabled);
    }

    // Long movies keep full float LUT precision by reducing phase modulo 1.0 in double.
    {
        MoviePlan longMovie = p;
        longMovie.fps = 60;
        longMovie.seconds = 3600;
        longMovie.palette.phaseOffset = 0.0f;
        longMovie.cycleSpeed = 5.0f;
        longMovie.Validate();
        // Frame 215999 is 1/60s before 3600s => 18000 - 5/60 cycles => 11/12 = 0.9166667
        const float latePhase = longMovie.PhaseAt(215999.0);
        ASSERT_GE(latePhase, 0.0f);
        ASSERT_LT(latePhase, 1.0f);
        ASSERT_NEAR(11.0f / 12.0f, latePhase, 1e-5f);
    }

    // Out-of-range or non-finite cycleSpeed values are rejected.
    for (float bad : { -5.5f, 5.5f, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity() })
    {
        MoviePlan badPlan = p;
        badPlan.cycleSpeed = bad;
        bool rejected = false;
        try { badPlan.Validate(); }
        catch (const std::invalid_argument&) { rejected = true; }
        ASSERT_TRUE(rejected);
    }

    // CPU RenderMovieFrame with cycleSpeed matches a static render at phase = PhaseAt(frame) and differs from frame 0.
    MoviePlan flowing = SmallMovie();
    flowing.width = 48; flowing.height = 36;
    flowing.fps = 24; flowing.seconds = 2;
    flowing.start.SetCenter(-0.75, 0.12);
    flowing.targetX = flowing.start.hpCenterX; flowing.targetY = flowing.start.hpCenterY;
    flowing.start.zoom = 2.0; flowing.endZoom = 2.0; // static camera isolates phase change
    flowing.palette.phaseOffset = 0.1f;
    flowing.cycleSpeed = 0.5f;
    flowing.useGpu = false;

    MoviePlan staticAtFrame12 = flowing;
    staticAtFrame12.palette.phaseOffset = flowing.PhaseAt(12.0);
    staticAtFrame12.cycleSpeed = 0.0f;

    std::atomic<bool> cancel{};
    FractalEngine cpu(ExecutionMode::Automatic);
    const auto frame0 = RenderMovieFrame(flowing, 0.0, cancel, {}, flowing.height, &cpu);
    const auto frame12 = RenderMovieFrame(flowing, 12.0, cancel, {}, flowing.height, &cpu);
    const auto expected12 = RenderMovieFrame(staticAtFrame12, 12.0, cancel, {}, staticAtFrame12.height, &cpu);
    ASSERT_FALSE(frame0 == frame12);
    ASSERT_TRUE(frame12 == expected12);
}

TEST_CASE(Movie, ResampleKeyframeFrameValidatesSecondaryAndHandlesFullBlendWeight)
{
    FractalConfig cam;
    cam.width = 16;
    cam.height = 12;
    cam.SetCenter(-0.75, 0.0);
    cam.zoom = 2.0;

    const size_t n = static_cast<size_t>(cam.width) * static_cast<size_t>(cam.height);
    const uint32_t kRed = 0xFFFF0000u;
    const uint32_t kBlue = 0xFF0000FFu;
    const std::vector<uint32_t> primaryPixels(n, kRed);
    const std::vector<uint32_t> secondaryPixels(n, kBlue);
    const std::atomic<bool> cancel{ false };

    GpuMovieShutterParams shutter{};
    shutter.tapCount = 3;
    shutter.shiftX[0] = -0.25f; shutter.shiftY[0] = 0.0f; shutter.scale[0] = 1.0f;
    shutter.shiftX[1] =  0.00f; shutter.shiftY[1] = 0.0f; shutter.scale[1] = 1.0f;
    shutter.shiftX[2] =  0.25f; shutter.shiftY[2] = 0.0f; shutter.scale[2] = 1.0f;

    const GpuMovieShutterParams* shutterCases[2]{ nullptr, &shutter };

    // blendWeight == 1.0f must output 100% secondaryPixels in both non-shutter and shutter paths.
    for (const GpuMovieShutterParams* sp : shutterCases)
    {
        std::vector<uint32_t> out;
        ResampleKeyframeFrame(primaryPixels, cam, &secondaryPixels, &cam, 1.0f, cam, sp, out, cancel);
        ASSERT_EQ(n, out.size());
        for (uint32_t px : out)
        {
            ASSERT_EQ(kBlue, px);
        }
    }

    // Invalid/undersized secondary keyframe must fail safely (empty output) rather than reading OOB.
    const std::vector<uint32_t> undersized(4, kBlue);
    FractalConfig zeroKf = cam;
    zeroKf.width = 0;
    for (const GpuMovieShutterParams* sp : shutterCases)
    {
        for (float w : { 0.5f, 1.0f })
        {
            std::vector<uint32_t> out1;
            ResampleKeyframeFrame(primaryPixels, cam, &undersized, &cam, w, cam, sp, out1, cancel);
            ASSERT_TRUE(out1.empty());

            std::vector<uint32_t> out2;
            ResampleKeyframeFrame(primaryPixels, cam, &secondaryPixels, &zeroKf, w, cam, sp, out2, cancel);
            ASSERT_TRUE(out2.empty());
        }
    }
}

TEST_CASE(Movie, VideoBitstreamRbspAnnexBAndSpsPatching)
{
    using namespace Fractal::detail;

    // 1. EscapeRbsp / UnescapeRbsp round-trip with 00 00 00..03 sequences + SplitAnnexB (3-byte & 4-byte start codes).
    {
        const std::vector<uint8_t> rbsp{ 0x67, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x02, 0x00, 0x00, 0x03, 0xAB };
        const auto escaped = EscapeRbsp(rbsp, 1);
        ASSERT_GT(escaped.size(), rbsp.size());
        const auto roundTripped = UnescapeRbsp(escaped.data(), escaped.size());
        ASSERT_TRUE(roundTripped == rbsp);

        std::vector<uint8_t> annexB{ 0, 0, 0, 1, 0x67, 0x42, 0x00, 0, 0, 1, 0x68, 0xCE, 0, 0, 0, 1, 0x65, 0x88, 0 };
        std::vector<std::pair<const uint8_t*, size_t>> nalus;
        SplitAnnexB(annexB.data(), annexB.size(), nalus);
        ASSERT_EQ(3u, nalus.size());
        ASSERT_EQ(2u, nalus[0].second);
        ASSERT_EQ(0x67u, nalus[0].first[0]);
        ASSERT_EQ(2u, nalus[1].second);
        ASSERT_EQ(0x68u, nalus[1].first[0]);
        ASSERT_EQ(2u, nalus[2].second);
        ASSERT_EQ(0x65u, nalus[2].first[0]);
    }

    struct LocalBitWriter
    {
        std::vector<uint8_t> bytes;
        int bitPos{};
        void WriteBit(uint32_t b)
        {
            if (bitPos == 0) bytes.push_back(0);
            if (b & 1u) bytes.back() |= static_cast<uint8_t>(1u << (7 - bitPos));
            bitPos = (bitPos + 1) & 7;
        }
        void WriteBits(uint32_t v, int n) { for (int i = n - 1; i >= 0; --i) WriteBit((v >> i) & 1u); }
        void WriteUE(uint32_t v)
        {
            const uint64_t code = static_cast<uint64_t>(v) + 1ull;
            int len = 0;
            for (uint64_t t = code; t > 1; t >>= 1) ++len;
            for (int i = 0; i < len; ++i) WriteBit(0);
            for (int i = len; i >= 0; --i) WriteBit(static_cast<uint32_t>((code >> i) & 1ull));
        }
        void WriteSE(int32_t v)
        {
            const uint32_t code = v <= 0
                ? static_cast<uint32_t>(-2 * static_cast<int64_t>(v))
                : static_cast<uint32_t>(2 * static_cast<int64_t>(v) - 1);
            WriteUE(code);
        }
        void WriteTrailingBits() { WriteBit(1); while (bitPos != 0) WriteBit(0); }
    };

    struct LocalBitReader
    {
        const uint8_t* data{};
        size_t bits{};
        size_t pos{};
        uint32_t ReadBit() { const uint32_t b = (data[pos >> 3] >> (7 - (pos & 7))) & 1u; ++pos; return b; }
        uint32_t ReadBits(int n) { uint32_t v = 0; for (int i = 0; i < n; ++i) v = (v << 1) | ReadBit(); return v; }
        uint32_t ReadUE()
        {
            int zeros = 0;
            while (ReadBit() == 0) ++zeros;
            return zeros == 0 ? 0u : ((1u << zeros) - 1u + ReadBits(zeros));
        }
        int32_t ReadSE()
        {
            const uint32_t code = ReadUE();
            return (code & 1u) ? static_cast<int32_t>((code + 1u) >> 1) : -static_cast<int32_t>(code >> 1);
        }
    };

    // 2. H.264 High-profile SPS: PatchH264Sps preserves timing/pic_struct/bitstream_restriction
    //    while patching crop and full-range BT.709/sRGB VUI, and rejects non-divisible odd crop.
    {
        LocalBitWriter bw;
        bw.WriteBits(0x67, 8); // SPS NAL header
        bw.WriteBits(100, 8);  // High profile
        bw.WriteBits(0, 8);
        bw.WriteBits(40, 8);
        bw.WriteUE(0); // sps_id
        bw.WriteUE(1); // chroma_format_idc = 4:2:0
        bw.WriteUE(0); // bit_depth_luma_minus8
        bw.WriteUE(0); // bit_depth_chroma_minus8
        bw.WriteBit(0); // qpprime
        bw.WriteBit(0); // scaling_matrix_present
        bw.WriteUE(0); // log2_max_frame_num_minus4
        bw.WriteUE(0); // poc_type
        bw.WriteUE(0); // log2_max_poc_lsb_minus4
        bw.WriteUE(2); // max_num_ref_frames
        bw.WriteBit(0); // gaps
        bw.WriteUE(19); // 20 MBs = 320
        bw.WriteUE(11); // 12 MBs = 192
        bw.WriteBit(1); // frame_mbs_only
        bw.WriteBit(1); // direct_8x8
        bw.WriteBit(0); // frame_cropping_flag
        bw.WriteBit(1); // vui_present
        bw.WriteBit(0); // aspect_ratio
        bw.WriteBit(0); // overscan
        bw.WriteBit(1); // video_signal_type (limited range -> should be overridden)
        bw.WriteBits(5, 3);
        bw.WriteBit(0);
        bw.WriteBit(0);
        bw.WriteBit(0); // chroma_loc
        bw.WriteBit(1); // timing_info_present
        bw.WriteBits(1, 32);
        bw.WriteBits(60, 32);
        bw.WriteBit(1); // fixed_frame_rate
        bw.WriteBit(0); // nal_hrd
        bw.WriteBit(0); // vcl_hrd
        bw.WriteBit(1); // pic_struct_present
        bw.WriteBit(1); // bitstream_restriction
        bw.WriteBit(1);
        bw.WriteUE(2); bw.WriteUE(1); bw.WriteUE(10); bw.WriteUE(10); bw.WriteUE(0); bw.WriteUE(2);
        bw.WriteTrailingBits();
        const auto sps = EscapeRbsp(bw.bytes, 1);

        // Odd 4:2:0 target width must safely return original unpatched SPS instead of truncating 1 px.
        ASSERT_TRUE(PatchH264Sps(sps.data(), sps.size(), 319, 180) == sps);

        const auto patched = PatchH264Sps(sps.data(), sps.size(), 320, 180);
        ASSERT_FALSE(patched == sps);
        const auto rbsp = UnescapeRbsp(patched.data(), patched.size());
        LocalBitReader br{ rbsp.data() + 1, (rbsp.size() - 1) * 8, 0 };
        ASSERT_EQ(100u, br.ReadBits(8));
        (void)br.ReadBits(16);
        (void)br.ReadUE(); (void)br.ReadUE(); (void)br.ReadUE(); (void)br.ReadUE();
        (void)br.ReadBit(); (void)br.ReadBit();
        (void)br.ReadUE(); (void)br.ReadUE(); (void)br.ReadUE(); (void)br.ReadUE(); (void)br.ReadBit();
        (void)br.ReadUE(); (void)br.ReadUE(); (void)br.ReadBit(); (void)br.ReadBit();
        ASSERT_EQ(1u, br.ReadBit()); // frame_cropping_flag
        ASSERT_EQ(0u, br.ReadUE());  // left
        ASSERT_EQ(0u, br.ReadUE());  // right
        ASSERT_EQ(0u, br.ReadUE());  // top
        ASSERT_EQ(6u, br.ReadUE());  // bottom = (192 - 180) / 2
        ASSERT_EQ(1u, br.ReadBit()); // vui_present
        ASSERT_EQ(1u, br.ReadBit()); // aspect_ratio_present
        ASSERT_EQ(1u, br.ReadBits(8)); // 1:1
        ASSERT_EQ(0u, br.ReadBit()); // overscan
        ASSERT_EQ(1u, br.ReadBit()); // video_signal_type
        ASSERT_EQ(5u, br.ReadBits(3));
        ASSERT_EQ(1u, br.ReadBit()); // full range
        ASSERT_EQ(1u, br.ReadBit()); // colour_desc
        ASSERT_EQ(1u, br.ReadBits(8));  // BT.709 primaries
        ASSERT_EQ(13u, br.ReadBits(8)); // sRGB transfer
        ASSERT_EQ(1u, br.ReadBits(8));  // BT.709 matrix
        ASSERT_EQ(0u, br.ReadBit()); // chroma_loc
        ASSERT_EQ(1u, br.ReadBit()); // timing_info preserved!
        ASSERT_EQ(1u, br.ReadBits(32));
        ASSERT_EQ(60u, br.ReadBits(32));
        ASSERT_EQ(1u, br.ReadBit());
        ASSERT_EQ(0u, br.ReadBit()); // nal_hrd
        ASSERT_EQ(0u, br.ReadBit()); // vcl_hrd
        ASSERT_EQ(1u, br.ReadBit()); // pic_struct preserved!
        ASSERT_EQ(1u, br.ReadBit()); // bitstream_restriction preserved!
        ASSERT_EQ(1u, br.ReadBit());
        ASSERT_EQ(2u, br.ReadUE()); ASSERT_EQ(1u, br.ReadUE());
        ASSERT_EQ(10u, br.ReadUE()); ASSERT_EQ(10u, br.ReadUE());
        ASSERT_EQ(0u, br.ReadUE()); ASSERT_EQ(2u, br.ReadUE());
    }

    // 3. HEVC SPS with scaling_list_data_present=1, 3 temporal layers (non-nested), VUI timing,
    //    and sps_extension_present=1: PatchHevcSps must patch cleanly and preserve all fields.
    {
        LocalBitWriter bw;
        bw.WriteBits(0x42, 8);
        bw.WriteBits(0x01, 8);
        bw.WriteBits(0, 4); // vps_id
        bw.WriteBits(2, 3); // max_sub_layers_minus1 = 2 -> 3 temporal layers
        bw.WriteBit(0);     // temporal_id_nesting_flag = 0
        for (int i = 0; i < 12; ++i) bw.WriteBits(static_cast<uint32_t>(i + 1), 8);
        for (int i = 0; i < 2; ++i) { bw.WriteBit(0); bw.WriteBit(0); } // sub_layer prof/lvl present
        for (int i = 2; i < 8; ++i) bw.WriteBits(0, 2); // reserved_zero_2bits
        bw.WriteUE(0);    // sps_id
        bw.WriteUE(1);    // chroma_format_idc = 4:2:0
        bw.WriteUE(1280); // pic_width
        bw.WriteUE(736);  // pic_height
        bw.WriteBit(0);   // conformance_window_flag
        bw.WriteUE(0);    // bit_depth_luma_minus8
        bw.WriteUE(0);    // bit_depth_chroma_minus8
        bw.WriteUE(4);    // log2_max_poc_minus4
        bw.WriteBit(0);   // sub_layer_ordering
        bw.WriteUE(1); bw.WriteUE(0); bw.WriteUE(0);
        bw.WriteUE(0); bw.WriteUE(3); bw.WriteUE(0); bw.WriteUE(3); bw.WriteUE(0); bw.WriteUE(0);
        bw.WriteBit(1); // scaling_list_enabled
        bw.WriteBit(1); // scaling_list_data_present_flag = 1!
        for (int sizeId = 0; sizeId < 4; ++sizeId)
        {
            const int step = (sizeId == 3) ? 3 : 1;
            for (int matrixId = 0; matrixId < 6; matrixId += step)
            {
                if (sizeId == 0 && matrixId == 0)
                {
                    bw.WriteBit(1); // explicit 4x4 scaling list
                    for (int k = 0; k < 16; ++k) bw.WriteSE(1);
                }
                else if (sizeId == 2 && matrixId == 0)
                {
                    bw.WriteBit(1); // explicit 16x16 scaling list with DC coef
                    bw.WriteSE(8);
                    for (int k = 0; k < 64; ++k) bw.WriteSE(0);
                }
                else
                {
                    bw.WriteBit(0); // predicted
                    bw.WriteUE(0);
                }
            }
        }
        bw.WriteBit(1); // amp
        bw.WriteBit(1); // sao
        bw.WriteBit(0); // pcm
        bw.WriteUE(0);  // num_st_rps
        bw.WriteBit(0); // lt_rps
        bw.WriteBit(1); // temporal_mvp
        bw.WriteBit(1); // strong_intra
        bw.WriteBit(1); // vui_present
        bw.WriteBit(0); // aspect
        bw.WriteBit(0); // overscan
        bw.WriteBit(0); // video_signal_type
        bw.WriteBit(0); // chroma_loc
        bw.WriteBit(0); // neutral
        bw.WriteBit(0); // field_seq
        bw.WriteBit(0); // frame_field
        bw.WriteBit(0); // default_display_window
        bw.WriteBit(1); // vui_timing_info_present
        bw.WriteBits(1001, 32);
        bw.WriteBits(30000, 32);
        bw.WriteBit(0); // poc_proportional
        bw.WriteBit(0); // hrd_present
        bw.WriteBit(1); // bitstream_restriction
        bw.WriteBit(1); bw.WriteBit(1); bw.WriteBit(1);
        bw.WriteUE(0); bw.WriteUE(2); bw.WriteUE(1); bw.WriteUE(10); bw.WriteUE(10);
        bw.WriteBit(1); // sps_extension_present_flag = 1!
        bw.WriteBits(0xB3, 8); // extension payload bits
        bw.WriteTrailingBits();
        const auto hevcSps = EscapeRbsp(bw.bytes, 2);

        HevcSpsInfo info{};
        ASSERT_TRUE(ParseHevcSpsInfo(hevcSps.data(), hevcSps.size(), info));
        ASSERT_EQ(3u, info.numTemporalLayers);
        ASSERT_EQ(0u, info.temporalIdNested);
        ASSERT_EQ(1u, info.chromaFormatIdc);
        ASSERT_EQ(0u, info.bitDepthLumaMinus8);
        ASSERT_EQ(0u, info.bitDepthChromaMinus8);

        // Truncated SPS (fails after reading temporal-layer header) must not partially mutate HevcSpsInfo.
        HevcSpsInfo failedInfo{};
        failedInfo.numTemporalLayers = 5;
        failedInfo.temporalIdNested = 0;
        ASSERT_FALSE(ParseHevcSpsInfo(hevcSps.data(), 18, failedInfo));
        ASSERT_EQ(1u, failedInfo.numTemporalLayers);
        ASSERT_EQ(1u, failedInfo.temporalIdNested);
        ASSERT_EQ(1u, failedInfo.chromaFormatIdc);
        ASSERT_EQ(0u, failedInfo.bitDepthLumaMinus8);
        ASSERT_EQ(0u, failedInfo.bitDepthChromaMinus8);

        // Odd 4:2:0 target height returns unpatched fallback.
        ASSERT_TRUE(PatchHevcSps(hevcSps.data(), hevcSps.size(), 1280, 719) == hevcSps);

        const auto patched = PatchHevcSps(hevcSps.data(), hevcSps.size(), 1280, 720);
        ASSERT_FALSE(patched == hevcSps);
        HevcSpsInfo patchedInfo{};
        ASSERT_TRUE(ParseHevcSpsInfo(patched.data(), patched.size(), patchedInfo));
        ASSERT_EQ(3u, patchedInfo.numTemporalLayers);
        ASSERT_EQ(0u, patchedInfo.temporalIdNested);

        // Verify crop window, full-range BT.709/sRGB VUI, timing info, and extension payload survived!
        const auto rbsp = UnescapeRbsp(patched.data(), patched.size());
        LocalBitReader br{ rbsp.data() + 2, (rbsp.size() - 2) * 8, 0 };
        (void)br.ReadBits(4 + 3 + 1);
        for (int i = 0; i < 12; ++i) (void)br.ReadBits(8);
        (void)br.ReadBits(4 + 12);
        (void)br.ReadUE(); (void)br.ReadUE(); (void)br.ReadUE(); (void)br.ReadUE();
        ASSERT_EQ(1u, br.ReadBit()); // conformance_window_flag
        ASSERT_EQ(0u, br.ReadUE());  // left
        ASSERT_EQ(0u, br.ReadUE());  // right
        ASSERT_EQ(0u, br.ReadUE());  // top
        ASSERT_EQ(8u, br.ReadUE());  // bottom = (736 - 720) / 2
        (void)br.ReadUE(); (void)br.ReadUE(); (void)br.ReadUE(); (void)br.ReadBit();
        (void)br.ReadUE(); (void)br.ReadUE(); (void)br.ReadUE();
        for (int i = 0; i < 6; ++i) (void)br.ReadUE();
        ASSERT_EQ(1u, br.ReadBit()); // scaling_list_enabled
        ASSERT_EQ(1u, br.ReadBit()); // scaling_list_data_present
        for (int sizeId = 0; sizeId < 4; ++sizeId)
        {
            const int step = (sizeId == 3) ? 3 : 1;
            for (int matrixId = 0; matrixId < 6; matrixId += step)
            {
                const uint32_t pm = br.ReadBit();
                if (!pm) { (void)br.ReadUE(); }
                else
                {
                    if (sizeId > 1) ASSERT_EQ(8, br.ReadSE());
                    const int n = std::min(64, 1 << (4 + (sizeId << 1)));
                    for (int k = 0; k < n; ++k) (void)br.ReadSE();
                }
            }
        }
        (void)br.ReadBit(); (void)br.ReadBit(); (void)br.ReadBit(); (void)br.ReadUE(); (void)br.ReadBit();
        (void)br.ReadBit(); (void)br.ReadBit();
        ASSERT_EQ(1u, br.ReadBit()); // vui_present
        ASSERT_EQ(1u, br.ReadBit()); ASSERT_EQ(1u, br.ReadBits(8)); // SAR 1:1
        ASSERT_EQ(0u, br.ReadBit()); // overscan
        ASSERT_EQ(1u, br.ReadBit()); ASSERT_EQ(5u, br.ReadBits(3)); ASSERT_EQ(1u, br.ReadBit());
        ASSERT_EQ(1u, br.ReadBit()); ASSERT_EQ(1u, br.ReadBits(8)); ASSERT_EQ(13u, br.ReadBits(8)); ASSERT_EQ(1u, br.ReadBits(8));
        (void)br.ReadBit(); (void)br.ReadBit(); (void)br.ReadBit(); (void)br.ReadBit(); (void)br.ReadBit();
        ASSERT_EQ(1u, br.ReadBit()); // vui_timing_info_present preserved!
        ASSERT_EQ(1001u, br.ReadBits(32));
        ASSERT_EQ(30000u, br.ReadBits(32));
        ASSERT_EQ(0u, br.ReadBit());
        ASSERT_EQ(0u, br.ReadBit());
        ASSERT_EQ(1u, br.ReadBit()); // bitstream_restriction preserved!
        (void)br.ReadBits(3);
        (void)br.ReadUE(); (void)br.ReadUE(); (void)br.ReadUE(); (void)br.ReadUE(); (void)br.ReadUE();
        ASSERT_EQ(1u, br.ReadBit()); // sps_extension_present_flag preserved!
        ASSERT_EQ(0xB3u, br.ReadBits(8));
    }
}

TEST_CASE(Movie, Mp4FileWriterConformanceBoxesAndNv12Accuracy)
{
    using namespace Fractal::detail;

    // 1. ConvertBgraToNv12FullRangeBT709 numeric accuracy across primaries and edge padding.
    {
        auto checkSolid = [](uint32_t bgra, int expY, int expCb, int expCr)
        {
            const std::vector<uint32_t> src(4 * 4, bgra);
            std::vector<uint8_t> nv12(6 * 4 * 3 / 2, 0);
            ConvertBgraToNv12FullRangeBT709(src.data(), 4, 4, nv12.data(), 6, 4);
            for (int y = 0; y < 4; ++y)
            {
                for (int x = 0; x < 6; ++x)
                {
                    ASSERT_LE(std::abs(static_cast<int>(nv12[static_cast<size_t>(y) * 6 + x]) - expY), 1);
                }
            }
            const uint8_t* uv = nv12.data() + 6 * 4;
            for (int cy = 0; cy < 2; ++cy)
            {
                for (int cx = 0; cx < 3; ++cx)
                {
                    ASSERT_LE(std::abs(static_cast<int>(uv[cy * 6 + cx * 2 + 0]) - expCb), 1);
                    ASSERT_LE(std::abs(static_cast<int>(uv[cy * 6 + cx * 2 + 1]) - expCr), 1);
                }
            }
        };
        checkSolid(0xFF000000u, 0,   128, 128); // Black
        checkSolid(0xFFFFFFFFu, 255, 128, 128); // White
        checkSolid(0xFFFF0000u, 54,  99,  255); // Pure Red (BT.709 full-range)
        checkSolid(0xFF00FF00u, 182, 30,  12);  // Pure Green
        checkSolid(0xFF0000FFu, 18,  255, 116); // Pure Blue
    }

    auto readAllBytes = [](const std::filesystem::path& p)
    {
        std::ifstream f(p, std::ios::binary);
        return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    };
    auto findFourCC = [](const std::vector<uint8_t>& buf, const char* tag) -> size_t
    {
        for (size_t i = 0; i + 4 <= buf.size(); ++i)
        {
            if (buf[i] == static_cast<uint8_t>(tag[0]) && buf[i + 1] == static_cast<uint8_t>(tag[1]) &&
                buf[i + 2] == static_cast<uint8_t>(tag[2]) && buf[i + 3] == static_cast<uint8_t>(tag[3]))
            {
                return i;
            }
        }
        return std::string::npos;
    };
    auto readBe32 = [](const std::vector<uint8_t>& buf, size_t off) -> uint32_t
    {
        return (static_cast<uint32_t>(buf[off]) << 24) |
               (static_cast<uint32_t>(buf[off + 1]) << 16) |
               (static_cast<uint32_t>(buf[off + 2]) << 8) |
               static_cast<uint32_t>(buf[off + 3]);
    };

    // 2. H.264 MP4 with negative/positive ctsOffset (including adjacent duplicate +2) -> RLE ctts v0 + edts/elst + iso6 brand + Baseline avcC.
    {
        File mp4;
        Mp4FileWriter writer;
        writer.Open(mp4.path.wstring(), MovieCodec::H264);
        const uint8_t samplePayload[]{ 0, 0, 0, 2, 0x65, 0x88 };
        writer.WriteSample(samplePayload, sizeof(samplePayload), 0, true);
        writer.WriteSample(samplePayload, sizeof(samplePayload), 2, false);
        writer.WriteSample(samplePayload, sizeof(samplePayload), 2, false);
        writer.WriteSample(samplePayload, sizeof(samplePayload), -1, false);
        writer.WriteSample(samplePayload, sizeof(samplePayload), 0, false);

        const std::vector<uint8_t> baselineSps{ 0x67, 66, 0xC0, 30, 0x80 };
        const std::vector<uint8_t> pps{ 0x68, 0xCE, 0x38, 0x80 };
        writer.Finalize(64, 48, 30, MovieCodec::H264, {}, baselineSps, pps);

        const auto bytes = readAllBytes(mp4.path);
        ASSERT_TRUE(findFourCC(bytes, "iso2") != std::string::npos);
        ASSERT_TRUE(findFourCC(bytes, "iso6") != std::string::npos);
        ASSERT_TRUE(findFourCC(bytes, "mp41") != std::string::npos);

        // Verify edts/elst box shifts firstMediaTime = 0 - (-1) = 1 across 5 samples.
        const size_t elstPos = findFourCC(bytes, "elst");
        ASSERT_TRUE(elstPos != std::string::npos);
        ASSERT_EQ(0u, readBe32(bytes, elstPos + 4)); // version 0
        ASSERT_EQ(1u, readBe32(bytes, elstPos + 8)); // entry_count = 1
        ASSERT_EQ(5u, readBe32(bytes, elstPos + 12)); // segment_duration = 5
        ASSERT_EQ(1u, readBe32(bytes, elstPos + 16)); // media_time = 1

        // Verify ctts is version 0 with RLE-merged non-negative shifted runs {(1,1), (2,3), (1,0), (1,1)}.
        const size_t cttsPos = findFourCC(bytes, "ctts");
        ASSERT_TRUE(cttsPos != std::string::npos);
        ASSERT_EQ(0u, readBe32(bytes, cttsPos + 4)); // version 0!
        ASSERT_EQ(4u, readBe32(bytes, cttsPos + 8)); // 4 RLE runs for 5 samples
        ASSERT_EQ(1u, readBe32(bytes, cttsPos + 12)); ASSERT_EQ(1u, readBe32(bytes, cttsPos + 16));
        ASSERT_EQ(2u, readBe32(bytes, cttsPos + 20)); ASSERT_EQ(3u, readBe32(bytes, cttsPos + 24));
        ASSERT_EQ(1u, readBe32(bytes, cttsPos + 28)); ASSERT_EQ(0u, readBe32(bytes, cttsPos + 32));
        ASSERT_EQ(1u, readBe32(bytes, cttsPos + 36)); ASSERT_EQ(1u, readBe32(bytes, cttsPos + 40));

        // Verify Baseline avcC omits the 4-byte High-profile extension (size = 8 + 6 + 2 + sps + 1 + 2 + pps).
        const size_t avcCPos = findFourCC(bytes, "avcC");
        ASSERT_TRUE(avcCPos != std::string::npos);
        const uint32_t avcCSize = readBe32(bytes, avcCPos - 4);
        ASSERT_EQ(static_cast<uint32_t>(8 + 6 + 2 + baselineSps.size() + 1 + 2 + pps.size()), avcCSize);
    }

    // 3. HEVC MP4 hvcC writes actual numTemporalLayers & temporalIdNested parsed from SPS.
    {
        File mp4;
        Mp4FileWriter writer;
        writer.Open(mp4.path.wstring(), MovieCodec::Hevc);
        const uint8_t samplePayload[]{ 0, 0, 0, 3, 0x26, 0x01, 0xAF };
        writer.WriteSample(samplePayload, sizeof(samplePayload), 0, true);

        // Minimal valid HEVC SPS with max_sub_layers_minus1 = 2 (3 layers), temporal_id_nesting = 0, 4:2:0, 8-bit.
        std::vector<uint8_t> spsRbsp(24, 0);
        spsRbsp[0] = 0x42;
        spsRbsp[1] = 0x01;
        spsRbsp[2] = 0x04; // vps_id=0 (0000), maxSubLayersMinus1=2 (010), nesting=0 (0) -> 0b00000100
        spsRbsp[3] = 0x01; // general_profile_idc = 1
        spsRbsp[14] = 120; // general_level_idc = 120
        // Next 16 bits = sub_layer flags (0), then UE(0)=1, UE(1)=010, UE(64)=0000001000001, UE(64), bit(0), UE(0), UE(0)
        // Use simple zero sub-layer flags + valid UE tail via EscapeRbsp:
        spsRbsp[15] = 0x00; spsRbsp[16] = 0x00; // 16 bits sub_layer flags + reserved
        // sps_id=0 (1), chroma=1 (010), w=1 (010), h=1 (010), conf=0 (0), bdL=0 (1), bdC=0 (1)
        // Bits: 1010_0100 1001_1000 = 0xA4, 0x98
        spsRbsp[17] = 0xA4;
        spsRbsp[18] = 0x98;
        const auto hevcSps = EscapeRbsp(spsRbsp, 2);
        const std::vector<uint8_t> vps{ 0x40, 0x01, 0x0C, 0x01 };
        const std::vector<uint8_t> pps{ 0x44, 0x01, 0xC1, 0x73 };
        writer.Finalize(64, 48, 30, MovieCodec::Hevc, vps, hevcSps, pps);

        const auto bytes = readAllBytes(mp4.path);
        const size_t hvcCPos = findFourCC(bytes, "hvcC");
        ASSERT_TRUE(hvcCPos != std::string::npos);
        // hvcC payload starts at hvcCPos + 4; byte offset 21 holds (numTemporalLayers<<3)|(temporalIdNested<<2)|3.
        ASSERT_EQ(0x1Bu, bytes[hvcCPos + 4 + 21]);
    }
}

TEST_CASE(Movie, MovieWriterRejectsOddDimensionsAndHonorsCancelToken)
{
    // ValidateForEncoding rejects odd dimensions, while Validate allows raw frame rendering tests.
    auto oddPlan = SmallMovie();
    oddPlan.width = 33;
    oddPlan.Validate();
    bool rejectedPlan = false;
    try { oddPlan.ValidateForEncoding(); }
    catch (const std::invalid_argument&) { rejectedPlan = true; }
    ASSERT_TRUE(rejectedPlan);

    File oddFile;
    bool rejectedWriter = false;
    try { MovieWriter writer(oddFile.path.wstring(), 33, 24, 24); }
    catch (const std::invalid_argument&) { rejectedWriter = true; }
    ASSERT_TRUE(rejectedWriter);

    // Pre-canceled cancelToken causes MovieWriter::WriteFrame/Finish to exit immediately without finalizing a moov box.
    File canceledFile;
    std::atomic<bool> cancel{ true };
    {
        MovieWriter writer(canceledFile.path.wstring(), 128, 96, 24, MovieCodec::H264, &cancel);
        ASSERT_TRUE(writer.ActiveCodec() == MovieCodec::H264);
        const std::vector<uint32_t> frame(128 * 96, 0xFF336699u);
        writer.WriteFrame(frame);
        writer.Finish();
    }
    if (std::filesystem::exists(canceledFile.path))
    {
        const auto bytes = Read(canceledFile.path);
        ASSERT_TRUE(std::search(bytes.begin(), bytes.end(), "moov", "moov" + 4) == bytes.end());
    }
}

TEST_CASE(Movie, StripResamplerProducesSeamlessOutputAcrossMultiStripBoundaries)
{
    FractalConfig kf;
    kf.width = 240;
    kf.height = 180;
    kf.SetCenter(-0.75, 0.0);
    kf.zoom = 1.5;

    FractalConfig kfB = kf;
    kfB.SetCenter(-0.74, 0.02);
    kfB.zoom = 1.85;

    FractalConfig outCam = kf;
    outCam.width = 192;
    outCam.height = 160; // > 2 * 64 rows -> exercises 3 horizontal strips (0..63, 64..127, 128..159)
    outCam.zoom = 2.1;

    // Mix smooth gradients with crisp high-contrast edges so any off-by-one strip seam fails exact equality.
    std::vector<uint32_t> primary(static_cast<size_t>(kf.width) * kf.height);
    std::vector<uint32_t> secondary(static_cast<size_t>(kf.width) * kf.height);
    for (int y = 0; y < kf.height; ++y)
    {
        for (int x = 0; x < kf.width; ++x)
        {
            const bool checker = (((x / 7) + (y / 9)) & 1) != 0;
            const uint32_t r = checker ? 240u : static_cast<uint32_t>(x * 255 / (kf.width - 1));
            const uint32_t g = static_cast<uint32_t>(y * 255 / (kf.height - 1));
            const uint32_t b = checker ? 30u : static_cast<uint32_t>((x + y) * 191 / (kf.width + kf.height));
            primary[static_cast<size_t>(y) * kf.width + x] = 0xFF000000u | (r << 16) | (g << 8) | b;
            secondary[static_cast<size_t>(y) * kf.width + x] = 0xFF000000u | (b << 16) | (r << 8) | g;
        }
    }

    // Independent unstripped full-frame 2-pass Mitchell-Netravali reference for bit-exact equivalence verification.
    auto fullFrameReference = [](
        const std::vector<uint32_t>& src,
        const FractalConfig& srcKf,
        const FractalConfig& dstCam) -> std::vector<float>
    {
        auto mitchell = [](float x) noexcept -> float
        {
            x = std::abs(x);
            if (x < 1.0f) return ((7.0f * x - 12.0f) * x * x + (16.0f / 3.0f)) * (1.0f / 6.0f);
            if (x < 2.0f) return (((-7.0f / 3.0f) * x + 12.0f) * x - 20.0f) * x * (1.0f / 6.0f) + (32.0f / 18.0f);
            return 0.0f;
        };
        struct RefTaps { int start{}; int count{}; float w[16]{}; };
        auto buildTaps = [&](int outSize, int srcSize, double offset, double rho)
        {
            std::vector<RefTaps> taps(static_cast<size_t>(outSize));
            const double scale = std::max(1.0, rho);
            const double invScale = 1.0 / scale;
            const double support = 2.0 * scale;
            const double outHalf = static_cast<double>(outSize) * 0.5;
            const double srcHalf = static_cast<double>(srcSize) * 0.5;
            for (int i = 0; i < outSize; ++i)
            {
                const double rel = static_cast<double>(i) + 0.5 - outHalf;
                const double center = srcHalf + offset + rho * rel - 0.5;
                int i0 = static_cast<int>(std::floor(center - support)) + 1;
                int i1 = static_cast<int>(std::floor(center + support));
                if (i1 - i0 + 1 > 16)
                {
                    const int mid = static_cast<int>(std::floor(center));
                    i0 = mid - 7;
                    i1 = i0 + 15;
                }
                i0 = std::clamp(i0, 0, srcSize - 1);
                i1 = std::clamp(i1, i0, srcSize - 1);
                RefTaps t{};
                t.start = i0;
                t.count = i1 - i0 + 1;
                float sum = 0.0f;
                for (int k = 0; k < t.count; ++k)
                {
                    t.w[k] = mitchell(static_cast<float>((static_cast<double>(i0 + k) - center) * invScale));
                    sum += t.w[k];
                }
                if (sum > 1e-6f)
                {
                    const float invSum = 1.0f / sum;
                    for (int k = 0; k < t.count; ++k) t.w[k] *= invSum;
                }
                else
                {
                    t.start = std::clamp(static_cast<int>(std::lround(center)), 0, srcSize - 1);
                    t.count = 1;
                    t.w[0] = 1.0f;
                }
                taps[static_cast<size_t>(i)] = t;
            }
            return taps;
        };

        const auto tr = ComputeCameraToKeyframe(srcKf, dstCam);
        const auto xTaps = buildTaps(dstCam.width, srcKf.width, tr.offsetX, tr.rho);
        const auto yTaps = buildTaps(dstCam.height, srcKf.height, tr.offsetY, tr.rho);
        const auto& colors = detail::LinearSrgbTables::Instance();

        std::vector<float> horiz(static_cast<size_t>(srcKf.height) * dstCam.width * 3);
        for (int sy = 0; sy < srcKf.height; ++sy)
        {
            const uint32_t* sRow = src.data() + static_cast<size_t>(sy) * srcKf.width;
            float* dRow = horiz.data() + static_cast<size_t>(sy) * dstCam.width * 3;
            for (int ox = 0; ox < dstCam.width; ++ox)
            {
                const auto& t = xTaps[static_cast<size_t>(ox)];
                float b = 0.0f, g = 0.0f, r = 0.0f;
                for (int k = 0; k < t.count; ++k)
                {
                    const uint32_t px = sRow[t.start + k];
                    b += colors.decode[px & 255u] * t.w[k];
                    g += colors.decode[(px >> 8) & 255u] * t.w[k];
                    r += colors.decode[(px >> 16) & 255u] * t.w[k];
                }
                dRow[ox * 3 + 0] = b;
                dRow[ox * 3 + 1] = g;
                dRow[ox * 3 + 2] = r;
            }
        }

        std::vector<float> outLin(static_cast<size_t>(dstCam.width) * dstCam.height * 3);
        for (int oy = 0; oy < dstCam.height; ++oy)
        {
            const auto& t = yTaps[static_cast<size_t>(oy)];
            float* dRow = outLin.data() + static_cast<size_t>(oy) * dstCam.width * 3;
            for (int ox = 0; ox < dstCam.width; ++ox)
            {
                float b = 0.0f, g = 0.0f, r = 0.0f;
                for (int k = 0; k < t.count; ++k)
                {
                    const float* hPx = horiz.data() + (static_cast<size_t>(t.start + k) * dstCam.width + ox) * 3;
                    b += hPx[0] * t.w[k];
                    g += hPx[1] * t.w[k];
                    r += hPx[2] * t.w[k];
                }
                dRow[ox * 3 + 0] = std::clamp(b, 0.0f, 1.0f);
                dRow[ox * 3 + 1] = std::clamp(g, 0.0f, 1.0f);
                dRow[ox * 3 + 2] = std::clamp(r, 0.0f, 1.0f);
            }
        }
        return outLin;
    };

    auto encodeBgr = [](float b, float g, float r) noexcept -> uint32_t
    {
        const auto& colors = detail::LinearSrgbTables::Instance();
        const uint32_t sb = colors.encode[static_cast<size_t>(std::clamp(b * 4096.0f + 0.5f, 0.0f, 4096.0f))];
        const uint32_t sg = colors.encode[static_cast<size_t>(std::clamp(g * 4096.0f + 0.5f, 0.0f, 4096.0f))];
        const uint32_t sr = colors.encode[static_cast<size_t>(std::clamp(r * 4096.0f + 0.5f, 0.0f, 4096.0f))];
        return 0xFF000000u | (sr << 16) | (sg << 8) | sb;
    };

    const std::atomic<bool> cancel{ false };
    const auto refLinA = fullFrameReference(primary, kf, outCam);
    const auto refLinB = fullFrameReference(secondary, kfB, outCam);

    // 1. Single-keyframe strip resample must be bit-identical to unstripped full-frame resample.
    std::vector<uint32_t> outSingle;
    ResampleKeyframeFrame(primary, kf, nullptr, nullptr, 0.0f, outCam, nullptr, outSingle, cancel);
    ASSERT_EQ(static_cast<size_t>(outCam.width) * outCam.height, outSingle.size());
    for (size_t i = 0; i < outSingle.size(); ++i)
    {
        ASSERT_EQ(encodeBgr(refLinA[i * 3 + 0], refLinA[i * 3 + 1], refLinA[i * 3 + 2]), outSingle[i]);
    }

    // 2. Crossfade strip resample across 3 strips must be bit-identical to unstripped full-frame crossfade.
    constexpr float blendW = 0.35f;
    std::vector<uint32_t> outBlend;
    ResampleKeyframeFrame(primary, kf, &secondary, &kfB, blendW, outCam, nullptr, outBlend, cancel);
    ASSERT_EQ(static_cast<size_t>(outCam.width) * outCam.height, outBlend.size());
    for (size_t i = 0; i < outBlend.size(); ++i)
    {
        const uint32_t expected = encodeBgr(
            refLinA[i * 3 + 0] * (1.0f - blendW) + refLinB[i * 3 + 0] * blendW,
            refLinA[i * 3 + 1] * (1.0f - blendW) + refLinB[i * 3 + 1] * blendW,
            refLinA[i * 3 + 2] * (1.0f - blendW) + refLinB[i * 3 + 2] * blendW);
        ASSERT_EQ(expected, outBlend[i]);
    }

    // 2b. Fused shutter-blur + crossfade produces opaque pixels distinct from static crossfade and bounded near it.
    {
        GpuMovieShutterParams shutter{};
        shutter.tapCount = 5;
        const float shifts[5]{ -2.0f, -1.0f, 0.0f, 1.0f, 2.0f };
        const float scales[5]{ 1.04f, 1.02f, 1.0f, 0.98f, 0.96f };
        for (int k = 0; k < 5; ++k)
        {
            shutter.shiftX[k] = shifts[k];
            shutter.shiftY[k] = -0.5f * shifts[k];
            shutter.scale[k] = scales[k];
        }
        std::vector<uint32_t> outFused;
        ResampleKeyframeFrame(primary, kf, &secondary, &kfB, blendW, outCam, &shutter, outFused, cancel);
        ASSERT_EQ(outBlend.size(), outFused.size());
        size_t diffCount = 0;
        for (size_t i = 0; i < outFused.size(); ++i)
        {
            ASSERT_EQ(0xFFu, (outFused[i] >> 24) & 0xFFu);
            if (outFused[i] != outBlend[i]) ++diffCount;
        }
        ASSERT_GT(diffCount, outFused.size() / 4);
    }

    // 3. 8K-wide (7680x4320) crossfade strip resample exercises 68 horizontal strips and matches analytic linear-light blend.
    {
        FractalConfig kf8k;
        kf8k.width = 7680;
        kf8k.height = 4320;
        kf8k.SetCenter(-0.5, 0.0);
        kf8k.zoom = 1.0;

        FractalConfig out8k = kf8k;
        out8k.zoom = 1.25;

        const size_t n8k = static_cast<size_t>(kf8k.width) * kf8k.height;
        const uint32_t colA = 0xFF2060C0u;
        const uint32_t colB = 0xFFC04020u;
        std::vector<uint32_t> p8k(n8k, colA);
        std::vector<uint32_t> s8k(n8k, colB);
        std::vector<uint32_t> out8kPixels;
        constexpr float w8k = 0.4f;
        ResampleKeyframeFrame(p8k, kf8k, &s8k, &kf8k, w8k, out8k, nullptr, out8kPixels, cancel);
        ASSERT_EQ(n8k, out8kPixels.size());
        const auto& colors = detail::LinearSrgbTables::Instance();
        const uint32_t expectedUniform = encodeBgr(
            colors.decode[colA & 255u] * (1.0f - w8k) + colors.decode[colB & 255u] * w8k,
            colors.decode[(colA >> 8) & 255u] * (1.0f - w8k) + colors.decode[(colB >> 8) & 255u] * w8k,
            colors.decode[(colA >> 16) & 255u] * (1.0f - w8k) + colors.decode[(colB >> 16) & 255u] * w8k);
        for (int y : { 0, 63, 64, 127, 128, 2047, 2048, 4287, 4288, 4319 })
        {
            ASSERT_EQ(expectedUniform, out8kPixels[static_cast<size_t>(y) * out8k.width + 3840]);
        }
    }

    // 4. Exercise rho > 2.0 downscale (kMaxTaps1D = 16) in CompositeInnerKeyframe across >64 rows,
    //    verifying untouched exterior, feathered seam, and overwritten interior regions.
    FractalConfig outerKf = outCam;
    outerKf.width = 200;
    outerKf.height = 160;
    outerKf.zoom = 0.5; // rho = (kf.width / kf.zoom) / (outerKf.width / outerKf.zoom) = 3.0!
    constexpr uint32_t kOuterSentinel = 0xFF102030u;
    std::vector<uint32_t> outerPixels(static_cast<size_t>(outerKf.width) * outerKf.height, kOuterSentinel);
    KeyframeInnerRect rect{};
    rect.valid = true;
    rect.x0 = 20; rect.x1 = 180; rect.y0 = 10; rect.y1 = 150;
    rect.blendX0 = 16; rect.blendX1 = 184; rect.blendY0 = 6; rect.blendY1 = 154;
    CompositeInnerKeyframe(outerPixels, outerKf, primary, kf, rect, cancel);
    // Exterior outside blendRect must stay completely untouched
    ASSERT_EQ(kOuterSentinel, outerPixels[static_cast<size_t>(0) * outerKf.width + 0]);
    ASSERT_EQ(kOuterSentinel, outerPixels[static_cast<size_t>(5) * outerKf.width + 100]);
    ASSERT_EQ(kOuterSentinel, outerPixels[static_cast<size_t>(159) * outerKf.width + 199]);
    // Interior inside innerRect must be overwritten and opaque
    const uint32_t centerPx = outerPixels[static_cast<size_t>(75) * outerKf.width + 100];
    ASSERT_NE(kOuterSentinel, centerPx);
    ASSERT_EQ(0xFFu, (centerPx >> 24) & 0xFFu);
    // Feathered border between blendRect and innerRect must blend smoothly between sentinel and inner content
    bool anyFeatheredPixelModified = false;
    for (int y = rect.blendY0 + 1; y < rect.y0; ++y)
    {
        for (int x = rect.x0; x < rect.x1; ++x)
        {
            const uint32_t px = outerPixels[static_cast<size_t>(y) * outerKf.width + x];
            ASSERT_EQ(0xFFu, (px >> 24) & 0xFFu);
            if (px != kOuterSentinel) anyFeatheredPixelModified = true;
        }
    }
    ASSERT_TRUE(anyFeatheredPixelModified);
}

TEST_CASE(Movie, UnifiedBandRendererMatchesSingleBandAcrossMultiBandSubRectAndHalos)
{
    // 1. Verify HorizontalBandSlice halo clamping at top, interior, bottom, and single-band edges.
    {
        const auto single = detail::MakeHorizontalBandSlice(64, 0, 64, 0, 64);
        ASSERT_EQ(0, single.localRow);
        ASSERT_EQ(0, single.globalRow);
        ASSERT_EQ(64, single.visibleRows);
        ASSERT_EQ(0, single.topHalo);
        ASSERT_EQ(0, single.bottomHalo);
        ASSERT_EQ(0, single.firstGlobalY);
        ASSERT_EQ(64, single.bandHeight);

        const auto top = detail::MakeHorizontalBandSlice(64, 0, 64, 0, 16);
        ASSERT_EQ(0, top.topHalo);
        ASSERT_EQ(1, top.bottomHalo);
        ASSERT_EQ(17, top.bandHeight);

        const auto mid = detail::MakeHorizontalBandSlice(64, 0, 64, 16, 16);
        ASSERT_EQ(1, mid.topHalo);
        ASSERT_EQ(1, mid.bottomHalo);
        ASSERT_EQ(15, mid.firstGlobalY);
        ASSERT_EQ(18, mid.bandHeight);

        const auto bot = detail::MakeHorizontalBandSlice(64, 0, 64, 48, 16);
        ASSERT_EQ(1, bot.topHalo);
        ASSERT_EQ(0, bot.bottomHalo);
        ASSERT_EQ(47, bot.firstGlobalY);
        ASSERT_EQ(17, bot.bandHeight);

        // Sub-rect starting in interior (y0=10, height=20) gets both halos when inside [0, 64).
        const auto sub = detail::MakeHorizontalBandSlice(64, 10, 20, 0, 20);
        ASSERT_EQ(10, sub.globalRow);
        ASSERT_EQ(1, sub.topHalo);
        ASSERT_EQ(1, sub.bottomHalo);
        ASSERT_EQ(9, sub.firstGlobalY);
        ASSERT_EQ(22, sub.bandHeight);

        // Direct MakeBandCamera verification: full-frame band keeps centerY; top half shifts centerY up by fullH/4 steps.
        FractalConfig probe;
        probe.width = 128;
        probe.height = 64;
        probe.SetCenter(-0.75, 0.125);
        probe.zoom = 4.0;
        probe.renderStride = 4;
        probe.edgeRefine = true;
        const BigFloat step = detail::ComputeHorizontalBandStep(probe);
        const auto fullBandCam = detail::MakeBandCamera(probe, step, 64, single);
        ASSERT_EQ(64, fullBandCam.height);
        ASSERT_EQ(1, fullBandCam.renderStride);
        ASSERT_FALSE(fullBandCam.edgeRefine);
        ASSERT_TRUE(fullBandCam.hpCenterX == probe.hpCenterX);
        ASSERT_TRUE(fullBandCam.hpCenterY == probe.hpCenterY);

        const auto topHalf = detail::MakeHorizontalBandSlice(64, 0, 32, 0, 32);
        const auto topHalfCam = detail::MakeBandCamera(probe, step, 64, topHalf);
        ASSERT_EQ(33, topHalfCam.height);
        const BigFloat expectedCenterY = probe.hpCenterY + step.Mul(BigFloat((64.0 - 33.0) * 0.5));
        ASSERT_TRUE(topHalfCam.hpCenterY == expectedCenterY);

        // Defensive guard: non-positive maxBandRows returns false without looping.
        const std::atomic<bool> noCancel{ false };
        ASSERT_FALSE(detail::ForEachHorizontalBand(
            probe, step, 64, 0, 64, 0, 0, noCancel,
            [](const detail::HorizontalBandSlice&, const FractalConfig&) { return true; }));
    }

    // 2. Verify multi-band, 1-row halo-clamped, and sub-rect RenderBandedRect match 1-band bit-for-bit.
    FractalConfig cam;
    cam.fractalType = FractalType::Mandelbrot;
    cam.width = 128;
    cam.height = 64;
    cam.SetCenter(-0.75, 0.125);
    cam.zoom = 4.0;
    cam.maxIterations = 128;
    cam.renderStride = 1;
    cam.edgeRefine = false;

    PaletteSettings pal;
    pal.theme.SetPreset(PresetTheme::ElectricBlue);
    pal.lighting.enabled = true;
    pal.lighting.azimuthDeg = 135.0f;
    pal.lighting.elevationDeg = 45.0f;
    pal.lighting.strength = 1.0f;

    FractalEngine engine(ExecutionMode::Automatic);
    const std::atomic<bool> cancel{ false };
    const size_t total = static_cast<size_t>(cam.width) * static_cast<size_t>(cam.height);

    auto renderFullWithBands = [&](int bandRows)
    {
        std::vector<uint32_t> dst(total, 0u);
        const bool ok = detail::RenderBandedRect(
            cam, 0, 0, cam.width, cam.height, 0, bandRows, pal.theme, pal, nullptr, engine, cancel,
            [&](const detail::HorizontalBandSlice& slice, const uint32_t* vis, int subW, int leftHalo)
            {
                detail::CopyVisibleBandToRect(dst.data(), cam.width, 0, slice.globalRow, cam.width, slice.visibleRows, vis, subW, leftHalo);
                return true;
            });
        ASSERT_TRUE(ok);
        return dst;
    };

    const auto refSingleBand = renderFullWithBands(cam.height);
    const auto multiBand13 = renderFullWithBands(13);
    const auto singleRowBands = renderFullWithBands(1);
    ASSERT_TRUE(refSingleBand == multiBand13);
    ASSERT_TRUE(refSingleBand == singleRowBands);

    // Sub-rect composition covering the entire 128x64 canvas with exact dyadic sub-widths:
    // Top [0..17), Bottom [47..64), Middle-Left [0..63) (subW=64), Middle-Center [63..65) (subW=4),
    // and Middle-Right [65..128) (subW=64) -> every single pixel matches refSingleBand bit-for-bit!
    std::vector<uint32_t> composed(total, 0u);
    const std::array<std::array<int, 4>, 5> rects{{
        { 0, 0, 128, 17 },
        { 0, 47, 128, 17 },
        { 0, 17, 63, 30 },
        { 63, 17, 2, 30 },
        { 65, 17, 63, 30 }
    }};
    for (const auto& r : rects)
    {
        const bool ok = detail::RenderBandedRect(
            cam, r[0], r[1], r[2], r[3], 0, 9, pal.theme, pal, nullptr, engine, cancel,
            [&](const detail::HorizontalBandSlice& slice, const uint32_t* vis, int subW, int leftHalo)
            {
                detail::CopyVisibleBandToRect(composed.data(), cam.width, r[0], slice.globalRow, r[2], slice.visibleRows, vis, subW, leftHalo);
                return true;
            });
        ASSERT_TRUE(ok);
    }
    ASSERT_TRUE(refSingleBand == composed);

    // 3. Verify RenderMovieFrame band-size invariance matches single-band output bit-for-bit.
    MoviePlan plan = SmallMovie();
    plan.width = 64;
    plan.height = 48;
    plan.useGpu = false;
    plan.palette = pal;
    const auto frameSingle = RenderMovieFrame(plan, 0.0, cancel, {}, 48, &engine);
    const auto frameBanded = RenderMovieFrame(plan, 0.0, cancel, {}, 11, &engine);
    ASSERT_TRUE(frameSingle == frameBanded);

    // 4. Verify shared zoom pyramid chunking and work estimation match PlanZoomKeyframes.
    ASSERT_EQ(3u, ComputeZoomPyramidChunkEnd(0, 10, 6));
    ASSERT_EQ(9u, ComputeZoomPyramidChunkEnd(3, 10, 6));
    ASSERT_EQ(10u, ComputeZoomPyramidChunkEnd(9, 10, 6));
    ASSERT_FALSE(ShouldSkipZoomOutInnerRect(0, true));
    ASSERT_TRUE(ShouldSkipZoomOutInnerRect(1, true));
    ASSERT_FALSE(ShouldSkipZoomOutInnerRect(kZoomOutEqualizeChunk, true));
    ASSERT_TRUE(ShouldSkipZoomOutInnerRect(kZoomOutEqualizeChunk, false));

    MoviePlan pyrPlan = SmallMovie();
    pyrPlan.width = 64;
    pyrPlan.height = 48;
    pyrPlan.seconds = 4;
    pyrPlan.fps = 24;
    pyrPlan.start.zoom = 1.0;
    pyrPlan.endZoom = 64.0;
    const auto pyr = PlanZoomKeyframes(pyrPlan);
    ASSERT_TRUE(pyr.enabled);
    ASSERT_EQ(pyr.estimatedKeyframePixels, EstimateZoomPyramidWorkPixels(pyr, pyrPlan.autoScaleIterations));
}

TEST_CASE(Movie, AudioReactiveMovieExportProducesDifferentFramesAndDecodableAudioTrack)
{
    // Generate a deterministic 2-second 48 kHz stereo WAV with punchy bass kicks
    File wavHolder;
    const std::filesystem::path wavPath = wavHolder.dir / L"soundtrack.wav";
    {
        DecodedAudioTrack track;
        track.sampleRate = 48000;
        track.channels = 2;
        const size_t totalFrames = 48000 * 2;
        track.interleavedPcm.assign(totalFrames * 2, 0.0f);
        constexpr double kTwoPi = 6.283185307179586476925286766559;
        for (size_t i = 0; i < totalFrames; ++i)
        {
            const double t = static_cast<double>(i) / 48000.0;
            const double inBeat = std::fmod(t, 0.5);
            float s = 0.0f;
            if (inBeat < 0.09)
            {
                s += static_cast<float>(0.85 * std::exp(-inBeat * 24.0) * std::sin(kTwoPi * 65.0 * inBeat));
            }
            s += static_cast<float>(0.12 * std::sin(kTwoPi * 440.0 * t));
            track.interleavedPcm[i * 2] = s;
            track.interleavedPcm[i * 2 + 1] = s;
        }
        WriteWavPcm(wavPath.wstring(), track);
    }

    // Export a silent baseline movie and an audio-reactive movie from the same camera
    MoviePlan basePlan = SmallMovie();
    basePlan.width = 96;
    basePlan.height = 64;
    basePlan.seconds = 2;
    basePlan.fps = 24;
    basePlan.useGpu = false;
    basePlan.palette.theme.SetPreset(PresetTheme::ElectricBlue);

    File silentOut;
    {
        MovieExporter exporter(basePlan, silentOut.path.wstring());
        WaitFor(exporter);
        const auto status = exporter.Progress();
        ASSERT_TRUE(status.error.empty());
        ASSERT_FALSE(status.canceled);
        ASSERT_EQ(basePlan.FrameCount(), status.completed);
    }

    MoviePlan audioPlan = basePlan;
    audioPlan.audioPath = wavPath.wstring();
    audioPlan.audioReactEnabled = true;
    audioPlan.audioMuxEnabled = HasAacEncoderMft();
    audioPlan.audioReactivity = AudioReactivitySettings::FromPreset(AudioReactivityPreset::BeatPulse);
    audioPlan.audioReactivity.sensitivity = 1.6f;

    File audioOut;
    {
        MovieExporter exporter(audioPlan, audioOut.path.wstring());
        WaitFor(exporter);
        const auto status = exporter.Progress();
        ASSERT_TRUE(status.error.empty());
        ASSERT_FALSE(status.canceled);
        ASSERT_EQ(audioPlan.FrameCount(), status.completed);
    }

    // Compare mid-movie frames: audio reactivity must visibly modulate palette/motion
    std::atomic<bool> cancel{};
    ASSERT_TRUE(audioPlan.PrepareAudioTimeline(cancel));
    const auto silentMid = RenderMovieFrame(basePlan, 24.0, cancel);
    const auto reactiveMid = RenderMovieFrame(audioPlan, 24.0, cancel);
    ASSERT_EQ(silentMid.size(), reactiveMid.size());
    ASSERT_GT(FilteredPixelError(silentMid, reactiveMid, basePlan.width, basePlan.height), 2.0);

    // Verify BOTH exported MP4 video streams decode cleanly via IMFSourceReader and actually differ at frame 24,
    // and if AAC MFT is present verify Track 2 (soun / mp4a / esds) decodes as non-silent 48 kHz stereo PCM.
    const auto mp4Bytes = Read(audioOut.path);
    ASSERT_GT(mp4Bytes.size(), 512u);

    ScopedComMf comMf;
    auto decodeVideoStreamAndCaptureFrame = [&](const std::filesystem::path& path, int targetFrame, std::vector<uint8_t>& captured) -> int
    {
        ComPtr<IMFSourceReader> reader;
        ComPtr<IMFAttributes> attributes;
        ASSERT_TRUE(SUCCEEDED(MFCreateAttributes(&attributes, 1)));
        attributes->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
        ASSERT_TRUE(SUCCEEDED(MFCreateSourceReaderFromURL(path.c_str(), attributes.Get(), &reader)));

        const DWORD videoStream = static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM);
        ComPtr<IMFMediaType> nv12Type;
        ASSERT_TRUE(SUCCEEDED(MFCreateMediaType(&nv12Type)));
        ASSERT_TRUE(SUCCEEDED(nv12Type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video)));
        ASSERT_TRUE(SUCCEEDED(nv12Type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12)));
        ASSERT_TRUE(SUCCEEDED(reader->SetCurrentMediaType(videoStream, nullptr, nv12Type.Get())));

        int frames = 0;
        for (;;)
        {
            DWORD flags{};
            LONGLONG ts{};
            ComPtr<IMFSample> sample;
            ASSERT_TRUE(SUCCEEDED(reader->ReadSample(videoStream, 0, nullptr, &flags, &ts, &sample)));
            if (sample)
            {
                if (frames == targetFrame)
                {
                    ComPtr<IMFMediaBuffer> buf;
                    if (SUCCEEDED(sample->ConvertToContiguousBuffer(&buf)) && buf)
                    {
                        BYTE* ptr = nullptr;
                        DWORD len = 0;
                        if (SUCCEEDED(buf->Lock(&ptr, nullptr, &len)) && ptr && len > 0)
                        {
                            captured.assign(ptr, ptr + len);
                            buf->Unlock();
                        }
                    }
                }
                ++frames;
            }
            if (flags & MF_SOURCE_READERF_ENDOFSTREAM) break;
        }
        return frames;
    };

    std::vector<uint8_t> decodedSilentMid;
    std::vector<uint8_t> decodedAudioMid;
    ASSERT_EQ(static_cast<int>(basePlan.FrameCount()), decodeVideoStreamAndCaptureFrame(silentOut.path, 24, decodedSilentMid));
    ASSERT_EQ(static_cast<int>(audioPlan.FrameCount()), decodeVideoStreamAndCaptureFrame(audioOut.path, 24, decodedAudioMid));
    ASSERT_FALSE(decodedSilentMid.empty());
    ASSERT_EQ(decodedSilentMid.size(), decodedAudioMid.size());
    double nv12DiffSum = 0.0;
    for (size_t i = 0; i < decodedSilentMid.size(); ++i)
    {
        nv12DiffSum += std::abs(static_cast<double>(decodedSilentMid[i]) - static_cast<double>(decodedAudioMid[i]));
    }
    ASSERT_GT(nv12DiffSum / static_cast<double>(decodedSilentMid.size()), 1.5);

    if (audioPlan.audioMuxEnabled)
    {
        ASSERT_TRUE(std::search(mp4Bytes.begin(), mp4Bytes.end(), "soun", "soun" + 4) != mp4Bytes.end());
        ASSERT_TRUE(std::search(mp4Bytes.begin(), mp4Bytes.end(), "mp4a", "mp4a" + 4) != mp4Bytes.end());
        ASSERT_TRUE(std::search(mp4Bytes.begin(), mp4Bytes.end(), "esds", "esds" + 4) != mp4Bytes.end());

        ComPtr<IMFSourceReader> audioReader;
        ASSERT_TRUE(SUCCEEDED(MFCreateSourceReaderFromURL(audioOut.path.c_str(), nullptr, &audioReader)));
        const DWORD audioStream = static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM);
        ComPtr<IMFMediaType> pcmType;
        ASSERT_TRUE(SUCCEEDED(MFCreateMediaType(&pcmType)));
        ASSERT_TRUE(SUCCEEDED(pcmType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio)));
        ASSERT_TRUE(SUCCEEDED(pcmType->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_Float)));
        ASSERT_TRUE(SUCCEEDED(audioReader->SetCurrentMediaType(audioStream, nullptr, pcmType.Get())));

        ComPtr<IMFMediaType> actualType;
        ASSERT_TRUE(SUCCEEDED(audioReader->GetCurrentMediaType(audioStream, &actualType)));
        UINT32 ch = 0, sr = 0;
        ASSERT_TRUE(SUCCEEDED(actualType->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &ch)));
        ASSERT_TRUE(SUCCEEDED(actualType->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &sr)));
        ASSERT_EQ(2u, ch);
        ASSERT_EQ(48000u, sr);

        size_t totalDecodedFloats = 0;
        float peakAbs = 0.0f;
        for (;;)
        {
            DWORD flags{};
            LONGLONG ts{};
            ComPtr<IMFSample> sample;
            ASSERT_TRUE(SUCCEEDED(audioReader->ReadSample(audioStream, 0, nullptr, &flags, &ts, &sample)));
            if (sample)
            {
                ComPtr<IMFMediaBuffer> buf;
                if (SUCCEEDED(sample->ConvertToContiguousBuffer(&buf)) && buf)
                {
                    BYTE* ptr = nullptr;
                    DWORD len = 0;
                    if (SUCCEEDED(buf->Lock(&ptr, nullptr, &len)) && ptr)
                    {
                        const size_t n = len / sizeof(float);
                        const auto* f = reinterpret_cast<const float*>(ptr);
                        for (size_t i = 0; i < n; ++i)
                        {
                            peakAbs = std::max(peakAbs, std::abs(f[i]));
                        }
                        totalDecodedFloats += n;
                        buf->Unlock();
                    }
                }
            }
            if (flags & MF_SOURCE_READERF_ENDOFSTREAM) break;
        }
        // Expect ~2 seconds of stereo 48 kHz audio (192,000 floats) and audible non-zero peak
        ASSERT_GT(totalDecodedFloats, 150000u);
        ASSERT_GT(peakAbs, 0.1f);
    }
    else
    {
        std::cout << "             [ SKIP     ] No AAC encoder MFT on this host; skipped AAC mux verification.\n";
    }
}

TEST_CASE(Movie, MoviePlanValidationErrorsAndBuildShutterParams)
{
    auto expectInvalid = [](auto mutator)
    {
        MoviePlan p = SmallMovie();
        mutator(p);
        ASSERT_THROWS(p.Validate(), std::invalid_argument);
    };

    expectInvalid([](MoviePlan& p) { p.width = 0; });
    expectInvalid([](MoviePlan& p) { p.height = 4321; });
    expectInvalid([](MoviePlan& p) { p.fps = 29; });
    expectInvalid([](MoviePlan& p) { p.seconds = 0; });
    expectInvalid([](MoviePlan& p) { p.seconds = 3601; });
    expectInvalid([](MoviePlan& p) { p.start.zoom = std::numeric_limits<double>::quiet_NaN(); });
    expectInvalid([](MoviePlan& p) { p.endZoom = 0.0; });
    expectInvalid([](MoviePlan& p) { p.start.maxIterations = 0; });
    expectInvalid([](MoviePlan& p) { p.autoScaleIterations = true; p.baseIterations = 0; });
    expectInvalid([](MoviePlan& p) { p.cycleSpeed = 6.0f; });
    expectInvalid([](MoviePlan& p) { p.palette.frequency = 0.0f; });
    expectInvalid([](MoviePlan& p) { p.palette.lighting.enabled = true; p.palette.lighting.strength = -1.0f; });
    expectInvalid([](MoviePlan& p) { p.autoRetarget = true; p.endZoom = p.start.zoom; });
    expectInvalid([](MoviePlan& p) { p.autoRetarget = true; p.start.juliaSet = true; });
    expectInvalid([](MoviePlan& p) { p.audioStartOffsetSeconds = -0.1; });
    expectInvalid([](MoviePlan& p) { p.audioStartOffsetSeconds = std::numeric_limits<double>::infinity(); });
    expectInvalid([](MoviePlan& p) { p.audioPath = L"track.wav"; p.audioReactEnabled = false; p.audioMuxEnabled = false; });

    // EndZoomForSpeed rejects invalid inputs and clamps extremes
    ASSERT_THROWS(MoviePlan::EndZoomForSpeed(0.0, true, 1.0, 10), std::invalid_argument);
    ASSERT_THROWS(MoviePlan::EndZoomForSpeed(1.0, true, 0.1, 10), std::invalid_argument);
    ASSERT_THROWS(MoviePlan::EndZoomForSpeed(1.0, true, 1.0, 0), std::invalid_argument);
    ASSERT_EQ(FractalEngine::MaxZoom, MoviePlan::EndZoomForSpeed(1.0, true, 5.0, 300));
    ASSERT_EQ(FractalEngine::MinZoom, MoviePlan::EndZoomForSpeed(1.0, false, 5.0, 100));

    // BuildShutterParams: disabled motionSmoothing -> false; static camera -> false; moving camera -> 7 finite taps
    MoviePlan p = SmallMovie();
    p.width = 160; p.height = 120;
    p.fps = 24; p.seconds = 2;
    p.start.SetCenter(-0.75, 0.0);
    p.targetX = p.start.hpCenterX;
    p.targetY = p.start.hpCenterY;
    p.start.zoom = 1.0;
    p.endZoom = 16.0;
    p.motionSmoothing = false;

    GpuMovieShutterParams shutter{};
    ASSERT_FALSE(detail::BuildShutterParams(p, 10.0, p.CameraAt(10.0), shutter));
    ASSERT_EQ(0u, shutter.tapCount);

    p.motionSmoothing = true;
    p.endZoom = 1.0; // static camera (0 corner motion < 0.05 px) -> false
    ASSERT_FALSE(detail::BuildShutterParams(p, 10.0, p.CameraAt(10.0), shutter));
    ASSERT_EQ(0u, shutter.tapCount);

    p.endZoom = 16.0; // active zoom -> true with 7 finite taps, centered at tap 3
    ASSERT_TRUE(detail::BuildShutterParams(p, 24.0, p.CameraAt(24.0), shutter));
    ASSERT_EQ(7u, shutter.tapCount);
    ASSERT_EQ(0.0f, shutter.shiftX[3]);
    ASSERT_EQ(0.0f, shutter.shiftY[3]);
    ASSERT_EQ(1.0f, shutter.scale[3]);
    ASSERT_GT(shutter.scale[0], 1.0f);
    ASSERT_LT(shutter.scale[6], 1.0f);
    for (uint32_t k = 0; k < shutter.tapCount; ++k)
    {
        ASSERT_TRUE(std::isfinite(shutter.shiftX[k]));
        ASSERT_TRUE(std::isfinite(shutter.shiftY[k]));
        ASSERT_TRUE(std::isfinite(shutter.scale[k]));
    }
}






