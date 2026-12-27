#include "pch.h"
#include "TestHarness.h"
#include "ConsoleLauncher.h"
#include "ImageExport.h"
#include "AudioTrack.h"
#include "MovieCli.h"
#include "MovieExport.h"
#include "ViewState.h"
#include "ViewStateJson.h"
#include <atomic>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <wincodec.h>
#include <wrl/client.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfreadwrite.lib")
#pragma comment(lib, "mfuuid.lib")

using namespace Fractal;
using Microsoft::WRL::ComPtr;
#include "MoviePlayback.h"
using MoviePlayback::DecodePlayerFrame;

namespace
{
    struct TempFile
    {
        std::filesystem::path path;
        explicit TempFile(const wchar_t* ext)
        {
            static std::atomic<uint64_t> seq{};
            path = std::filesystem::temp_directory_path() /
                (L"fractal-cli-test-" + std::to_wstring(GetCurrentProcessId()) +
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
}

TEST_CASE(MovieCli, NoArgsLaunchesGuiAndHelpShowsUsage)
{
    const auto empty = ParseMovieCli({});
    ASSERT_TRUE(empty.action == CliAction::LaunchGui);

    for (const wchar_t* flag : { L"--help", L"-h", L"/?" })
    {
        const auto help = ParseMovieCli({ flag });
        ASSERT_TRUE(help.action == CliAction::ShowHelp);
    }

    const std::wstring usage = MovieCliUsage();
    ASSERT_TRUE(usage.find(L"--export-movie") != std::wstring::npos);
    ASSERT_TRUE(usage.find(L"--resolution") != std::wstring::npos);
    ASSERT_TRUE(usage.find(L"--config") != std::wstring::npos);
    ASSERT_TRUE(usage.find(L"--auto-target") != std::wstring::npos);
}

TEST_CASE(MovieCli, ParsesMinimalExportMovieAndDefaults)
{
    const auto a = ParseMovieCli({ L"--export-movie", L"zoom.mp4" });
    ASSERT_TRUE(a.action == CliAction::ExportMovie);
    ASSERT_TRUE(a.options.outputPath == L"zoom.mp4");
    ASSERT_EQ(1920, a.options.plan.width);
    ASSERT_EQ(1080, a.options.plan.height);
    ASSERT_EQ(30, a.options.plan.fps);
    ASSERT_EQ(30, a.options.plan.seconds);
    ASSERT_TRUE(a.options.plan.codec == MovieCodec::H264);
    ASSERT_TRUE(a.options.plan.motionSmoothing);
    ASSERT_TRUE(a.options.plan.useGpu);
    ASSERT_TRUE(a.options.plan.autoScaleIterations);
    ASSERT_FALSE(a.options.plan.autoRetarget);
    ASSERT_NEAR(1.0, a.options.plan.start.zoom, 1e-12);
    ASSERT_NEAR(std::exp2(30.0), a.options.plan.endZoom, 1e-6);

    const auto b = ParseMovieCli({ L"--export-movie=out.mp4" });
    ASSERT_TRUE(b.action == CliAction::ExportMovie);
    ASSERT_TRUE(b.options.outputPath == L"out.mp4");

    const auto c = ParseMovieCli({ L"--export-movie", L"-o", L"alt.mp4" });
    ASSERT_TRUE(c.action == CliAction::ExportMovie);
    ASSERT_TRUE(c.options.outputPath == L"alt.mp4");
}

TEST_CASE(MovieCli, ParsesAllVideoMotionRenderAndColorOptions)
{
    const std::wstring deepX = L"-0.743643887037158704752191506114774";
    const std::wstring deepY = L"0.131825904205311970493132056385139";

    const auto parsed = ParseMovieCli({
        L"--export-movie", L"deep.mp4",
        L"--fractal", L"burning-ship",
        L"--center-x", deepX,
        L"--center-y", deepY,
        L"--target-x=-1.75",
        L"--target-y=+0.03",
        L"--start-zoom", L"2.5",
        L"--end-zoom", L"25000",
        L"--resolution", L"4k",
        L"--fps", L"60",
        L"--duration", L"12",
        L"--codec", L"hevc",
        L"--no-motion-smoothing",
        L"--iterations", L"1200",
        L"--no-smooth",
        L"--cpu",
        L"--theme", L"inferno",
        L"--frequency", L"2.5",
        L"--phase", L"0.25",
        L"--invert",
        L"--interior-color", L"#112233",
        L"--quiet"
    });
    ASSERT_TRUE(parsed.action == CliAction::ExportMovie);
    const MoviePlan& p = parsed.options.plan;
    ASSERT_TRUE(p.start.fractalType == FractalType::BurningShip);
    BigFloat expectedX, expectedY;
    ASSERT_TRUE(BigFloat::TryParse(deepX, expectedX));
    ASSERT_TRUE(BigFloat::TryParse(deepY, expectedY));
    ASSERT_TRUE((p.start.hpCenterX - expectedX).Abs().ToDouble() < 1e-30);
    ASSERT_TRUE((p.start.hpCenterY - expectedY).Abs().ToDouble() < 1e-30);
    ASSERT_NEAR(-1.75, p.targetX.ToDouble(), 1e-12);
    ASSERT_NEAR(0.03, p.targetY.ToDouble(), 1e-12);
    ASSERT_NEAR(2.5, p.start.zoom, 1e-12);
    ASSERT_NEAR(25000.0, p.endZoom, 1e-9);
    ASSERT_EQ(3840, p.width);
    ASSERT_EQ(2160, p.height);
    ASSERT_EQ(60, p.fps);
    ASSERT_EQ(12, p.seconds);
    ASSERT_TRUE(p.codec == MovieCodec::Hevc);
    ASSERT_FALSE(p.motionSmoothing);
    ASSERT_EQ(1200, p.start.maxIterations);
    ASSERT_FALSE(p.autoScaleIterations);
    ASSERT_FALSE(p.start.smooth);
    ASSERT_FALSE(p.useGpu);
    ASSERT_TRUE(p.palette.theme.CurrentPreset() == PresetTheme::Inferno);
    ASSERT_NEAR(2.5f, p.palette.frequency, 1e-6f);
    ASSERT_NEAR(0.25f, p.palette.phaseOffset, 1e-6f);
    ASSERT_TRUE(p.palette.invert);
    ASSERT_EQ(0xFF112233u, p.palette.interiorColor);
    ASSERT_TRUE(parsed.options.quiet);

    // Custom WxH resolution plus individual width/height overrides.
    const auto customRes = ParseMovieCli({
        L"--export-movie", L"small.mp4",
        L"--resolution", L"640x360",
        L"--width", L"320"
    });
    ASSERT_TRUE(customRes.action == CliAction::ExportMovie);
    ASSERT_EQ(320, customRes.options.plan.width);
    ASSERT_EQ(360, customRes.options.plan.height);
}

TEST_CASE(MovieCli, ParsesDirectionZoomSpeedAndAutoTarget)
{
    const auto zoomOut = ParseMovieCli({
        L"--export-movie", L"out.mp4",
        L"--start-zoom", L"64",
        L"--direction", L"out",
        L"--zoom-speed", L"2.0",
        L"--duration", L"3"
    });
    ASSERT_TRUE(zoomOut.action == CliAction::ExportMovie);
    ASSERT_NEAR(64.0, zoomOut.options.plan.start.zoom, 1e-12);
    ASSERT_NEAR(1.0, zoomOut.options.plan.endZoom, 1e-12);

    const auto autoPick = ParseMovieCli({
        L"--export-movie", L"auto.mp4",
        L"--auto-target",
        L"--seed", L"123456789",
        L"--duration", L"5"
    });
    ASSERT_TRUE(autoPick.action == CliAction::ExportMovie);
    ASSERT_TRUE(autoPick.options.plan.autoRetarget);
    ASSERT_EQ(123456789ull, autoPick.options.plan.targetSeed);
}

TEST_CASE(MovieCli, ParsesBookmarksAndExplicitOverrides)
{
    const auto seahorse = ParseMovieCli({
        L"--export-movie", L"seahorse.mp4",
        L"--bookmark", L"seahorse-valley",
        L"--start-zoom", L"1",
        L"--end-zoom", L"85000",
        L"--duration", L"10"
    });
    ASSERT_TRUE(seahorse.action == CliAction::ExportMovie);
    ASSERT_TRUE(seahorse.options.plan.start.fractalType == FractalType::Mandelbrot);
    ASSERT_NEAR(-0.7436438870371587, seahorse.options.plan.start.CenterX(), 1e-14);
    ASSERT_NEAR(0.1318259042053119, seahorse.options.plan.start.CenterY(), 1e-14);
    ASSERT_NEAR(1.0, seahorse.options.plan.start.zoom, 1e-12);
    ASSERT_NEAR(85000.0, seahorse.options.plan.endZoom, 1e-9);
    ASSERT_NEAR(seahorse.options.plan.start.CenterX(), seahorse.options.plan.targetX.ToDouble(), 1e-14);

    // Bookmark lookup without --fractal automatically selects the owning fractal.
    const auto grandMast = ParseMovieCli({
        L"--export-movie", L"mast.mp4",
        L"--bookmark", L"The Grand Mast"
    });
    ASSERT_TRUE(grandMast.action == CliAction::ExportMovie);
    ASSERT_TRUE(grandMast.options.plan.start.fractalType == FractalType::BurningShip);
    ASSERT_NEAR(-1.75, grandMast.options.plan.start.CenterX(), 1e-12);
    ASSERT_NEAR(35.0, grandMast.options.plan.start.zoom, 1e-12);
}

TEST_CASE(MovieCli, ParsesJuliaModeAndRejectsUnsupportedFractals)
{
    const auto julia = ParseMovieCli({
        L"--export-movie", L"julia.mp4",
        L"--julia", L"-0.75,0.1",
        L"--duration", L"4"
    });
    ASSERT_TRUE(julia.action == CliAction::ExportMovie);
    ASSERT_TRUE(julia.options.plan.start.juliaSet);
    ASSERT_TRUE(julia.options.plan.start.fractalType == FractalType::Mandelbrot);
    ASSERT_NEAR(-0.75, julia.options.plan.start.juliaX.ToDouble(), 1e-12);
    ASSERT_NEAR(0.1, julia.options.plan.start.juliaY.ToDouble(), 1e-12);
    ASSERT_NEAR(0.0, julia.options.plan.start.CenterX(), 1e-12);
    ASSERT_NEAR(0.0, julia.options.plan.start.CenterY(), 1e-12);

    const auto badFractal = ParseMovieCli({
        L"--export-movie", L"bad.mp4",
        L"--fractal", L"newton",
        L"--julia", L"-0.5,0.2"
    });
    ASSERT_TRUE(badFractal.action == CliAction::Error);

    const auto badAutoTarget = ParseMovieCli({
        L"--export-movie", L"bad.mp4",
        L"--julia", L"-0.75,0.1",
        L"--auto-target"
    });
    ASSERT_TRUE(badAutoTarget.action == CliAction::Error);
}

TEST_CASE(MovieCli, LoadsConfigJsonFromSerializeViewStateWithOverrides)
{
    FractalConfig cfg;
    cfg.fractalType = FractalType::Mandelbrot;
    BigFloat hpX, hpY;
    ASSERT_TRUE(BigFloat::TryParse("-0.743643887037158704752191506114774", hpX));
    ASSERT_TRUE(BigFloat::TryParse("+0.131825904205311970493132056385139", hpY));
    cfg.SetCenter(hpX, hpY);
    cfg.zoom = 1e25;
    cfg.width = 800;
    cfg.height = 600;
    cfg.maxIterations = 2400;
    cfg.smooth = false;

    ColorTheme customTheme;
    customTheme.SetStops({
        { 0.0f, 10, 20, 30 },
        { 0.5f, 120, 180, 240 },
        { 1.0f, 255, 250, 240 }
    });

    DirectionalLightingParams lit{};
    lit.enabled = true;
    lit.azimuthDeg = 225.0f;
    lit.elevationDeg = 32.0f;
    lit.strength = 1.6f;

    const std::wstring jsonW = SerializeViewState(cfg, customTheme, 1.75f, 0.35f, true, 0xFF050A14u, lit);
    TempFile configFile(L".json");
    {
        std::ofstream out(configFile.path, std::ios::binary);
        const std::string utf8 = WideToUtf8Ascii(jsonW);
        out.write(utf8.data(), static_cast<std::streamsize>(utf8.size()));
    }

    // Load config without overrides: movie keeps 1080p default (not GUI 800x600) while preserving deep coords & custom stops.
    const auto loaded = ParseMovieCli({
        L"--export-movie", L"from_cfg.mp4",
        L"--config", configFile.path.wstring(),
        L"--duration", L"2"
    });
    ASSERT_TRUE(loaded.action == CliAction::ExportMovie);
    const MoviePlan& p = loaded.options.plan;
    ASSERT_EQ(1920, p.width);
    ASSERT_EQ(1080, p.height);
    ASSERT_TRUE((p.start.hpCenterX - hpX).Abs().ToDouble() < 1e-30);
    ASSERT_TRUE((p.start.hpCenterY - hpY).Abs().ToDouble() < 1e-30);
    ASSERT_NEAR(1e25, p.start.zoom, 1e13);
    ASSERT_EQ(2400, p.start.maxIterations);
    ASSERT_FALSE(p.autoScaleIterations);
    ASSERT_FALSE(p.start.smooth);
    ASSERT_NEAR(1.75f, p.palette.frequency, 1e-5f);
    ASSERT_NEAR(0.35f, p.palette.phaseOffset, 1e-5f);
    ASSERT_TRUE(p.palette.invert);
    ASSERT_EQ(0xFF050A14u, p.palette.interiorColor);
    ASSERT_TRUE(p.palette.lighting.enabled);
    ASSERT_NEAR(225.0f, p.palette.lighting.azimuthDeg, 1e-4f);
    ASSERT_NEAR(32.0f, p.palette.lighting.elevationDeg, 1e-4f);
    ASSERT_NEAR(1.6f, p.palette.lighting.strength, 1e-4f);
    ASSERT_TRUE(p.palette.theme.CurrentPreset() == PresetTheme::Custom);
    ASSERT_EQ(3u, p.palette.theme.Stops().size());
    ASSERT_EQ(120u, static_cast<unsigned>(p.palette.theme.Stops()[1].r));

    // Explicit CLI options override fields from --config.
    const auto overridden = ParseMovieCli({
        L"--export-movie", L"override.mp4",
        L"--config", configFile.path.wstring(),
        L"--theme", L"viridis",
        L"--auto-iterations",
        L"--no-lighting",
        L"--duration", L"2"
    });
    ASSERT_TRUE(overridden.action == CliAction::ExportMovie);
    ASSERT_TRUE(overridden.options.plan.palette.theme.CurrentPreset() == PresetTheme::Viridis);
    ASSERT_TRUE(overridden.options.plan.autoScaleIterations);
    ASSERT_FALSE(overridden.options.plan.palette.lighting.enabled);

    // Explicit light parameter flags enable lighting automatically and propagate to --ascii too.
    const auto cliLit = ParseMovieCli({
        L"--ascii", L"--once",
        L"--light-azimuth", L"45",
        L"--light-elevation", L"60",
        L"--light-strength", L"1.25"
    });
    ASSERT_TRUE(cliLit.action == CliAction::ConsoleAscii);
    ASSERT_TRUE(cliLit.consoleOptions.palette.lighting.enabled);
    ASSERT_NEAR(45.0f, cliLit.consoleOptions.palette.lighting.azimuthDeg, 1e-4f);
    ASSERT_NEAR(60.0f, cliLit.consoleOptions.palette.lighting.elevationDeg, 1e-4f);
    ASSERT_NEAR(1.25f, cliLit.consoleOptions.palette.lighting.strength, 1e-4f);
}

TEST_CASE(MovieCli, RejectsInvalidAndConflictingArguments)
{
    const std::vector<std::vector<std::wstring>> invalidCases = {
        { L"--unknown-flag" },
        { L"--duration", L"10" }, // missing --export-movie
        { L"--export-movie" }, // missing output path
        { L"--export-movie=" },
        { L"--export-movie", L"a.mp4", L"-o", L"b.mp4" }, // duplicate output
        { L"--export-movie", L"a.mp4", L"--end-zoom", L"10", L"--zoom-speed", L"2" },
        { L"--export-movie", L"a.mp4", L"--end-zoom", L"10", L"--direction", L"out" },
        { L"--export-movie", L"a.mp4", L"--auto-target", L"--target-x", L"0" },
        { L"--export-movie", L"a.mp4", L"--auto-target", L"--direction", L"out" },
        { L"--export-movie", L"a.mp4", L"--fps", L"29" },
        { L"--export-movie", L"a.mp4", L"--duration", L"0" },
        { L"--export-movie", L"a.mp4", L"--duration", L"3601" },
        { L"--export-movie", L"a.mp4", L"--zoom-speed", L"0.1" },
        { L"--export-movie", L"a.mp4", L"--zoom-speed", L"5.5" },
        { L"--export-movie", L"a.mp4", L"--resolution", L"9999x9999" },
        { L"--export-movie", L"a.mp4", L"--resolution", L"not-a-res" },
        { L"--export-movie", L"a.mp4", L"--codec", L"vp9" },
        { L"--export-movie", L"a.mp4", L"--fractal", L"unknown" },
        { L"--export-movie", L"a.mp4", L"--theme", L"unknown" },
        { L"--export-movie", L"a.mp4", L"--bookmark", L"Nonexistent Place" },
        { L"--export-movie", L"a.mp4", L"--interior-color", L"#123" },
        { L"--export-movie", L"a.mp4", L"--quiet=1" },
        { L"--export-movie", L"a.mp4", L"--iterations", L"0" },
        { L"--export-movie", L"a.mp4", L"--lighting=1" },
        { L"--export-movie", L"a.mp4", L"--light-elevation", L"2" },
        { L"--export-movie", L"a.mp4", L"--light-elevation", L"90" },
        { L"--export-movie", L"a.mp4", L"--light-strength", L"-0.1" },
        { L"--export-movie", L"a.mp4", L"--light-strength", L"3.0" },
        { L"--export-movie", L"a.mp4", L"--coloring", L"unknown-style" },
        { L"--export-movie", L"a.mp4", L"--cycle-speed", L"5.5" },
        { L"--export-movie", L"a.mp4", L"--cycle-speed", L"-5.5" },
        { L"--export-movie", L"a.mp4", L"--cycle-speed", L"fast" },
        { L"--ascii", L"--once", L"--cycle-speed", L"0.2" },
        { L"--export-movie", L"a.mp4", L"--histogram=1" },
        { L"--export-movie", L"a.mp4", L"--config", L"C:\\does-not-exist-fractal-cli.json" }
    };

    for (const auto& args : invalidCases)
    {
        const auto res = ParseMovieCli(args);
        ASSERT_TRUE(res.action == CliAction::Error);
        ASSERT_FALSE(res.errorMessage.empty());
    }

    // Valid positive and negative --cycle-speed values parse cleanly for --export-movie.
    {
        const auto pos = ParseMovieCli({ L"--export-movie", L"flow.mp4", L"--cycle-speed", L"0.5" });
        ASSERT_TRUE(pos.action == CliAction::ExportMovie);
        ASSERT_NEAR(0.5f, pos.options.plan.cycleSpeed, 1e-6f);

        const auto neg = ParseMovieCli({ L"--export-movie", L"flow.mp4", L"--cycle-speed=-1.25" });
        ASSERT_TRUE(neg.action == CliAction::ExportMovie);
        ASSERT_NEAR(-1.25f, neg.options.plan.cycleSpeed, 1e-6f);

        ASSERT_TRUE(MovieCliUsage().find(L"--cycle-speed") != std::wstring::npos);
    }

    // --histogram / --auto-contrast / --no-histogram work for both --export-movie and --ascii, and round-trip via JSON config.
    {
        const auto movieHist = ParseMovieCli({ L"--export-movie", L"h.mp4", L"--histogram" });
        ASSERT_TRUE(movieHist.action == CliAction::ExportMovie);
        ASSERT_TRUE(movieHist.options.plan.palette.histogramEqualize);

        const auto asciiHist = ParseMovieCli({ L"--ascii", L"--once", L"--auto-contrast" });
        ASSERT_TRUE(asciiHist.action == CliAction::ConsoleAscii);
        ASSERT_TRUE(asciiHist.consoleOptions.palette.histogramEqualize);

        FractalConfig cfg;
        ColorTheme theme(PresetTheme::Inferno);
        const std::wstring jsonW = SerializeViewState(cfg, theme, 1.0f, 0.0f, false, 0xFF000000u, {}, true);
        TempFile histCfg(L".json");
        {
            std::ofstream out(histCfg.path, std::ios::binary);
            const std::string utf8 = WideToUtf8Ascii(jsonW);
            out.write(utf8.data(), static_cast<std::streamsize>(utf8.size()));
        }
        const auto fromJson = ParseMovieCli({ L"--export-movie", L"h.mp4", L"--config", histCfg.path.wstring() });
        ASSERT_TRUE(fromJson.action == CliAction::ExportMovie);
        ASSERT_TRUE(fromJson.options.plan.palette.histogramEqualize);

        const auto overridden = ParseMovieCli({ L"--export-movie", L"h.mp4", L"--config", histCfg.path.wstring(), L"--no-histogram" });
        ASSERT_TRUE(overridden.action == CliAction::ExportMovie);
        ASSERT_FALSE(overridden.options.plan.palette.histogramEqualize);

        ASSERT_TRUE(MovieCliUsage().find(L"--histogram") != std::wstring::npos);
    }

    // --coloring parses all modes for both --export-movie and --ascii, and round-trips through JSON config.
    {
        const std::array<std::pair<const wchar_t*, ColoringMode>, 6> cases{{
            { L"escape-time", ColoringMode::EscapeTime },
            { L"stripe", ColoringMode::StripeAverage },
            { L"trap-point", ColoringMode::OrbitTrapPoint },
            { L"trap-cross", ColoringMode::OrbitTrapCross },
            { L"trap-ring", ColoringMode::OrbitTrapRing },
            { L"dem", ColoringMode::DistanceEstimate }
        }};
        for (const auto& [token, expected] : cases)
        {
            const auto res = ParseMovieCli({ L"--export-movie", L"c.mp4", L"--coloring", token });
            ASSERT_TRUE(res.action == CliAction::ExportMovie);
            ASSERT_TRUE(res.options.plan.start.coloringMode == expected);
        }

        const auto asciiTrap = ParseMovieCli({ L"--ascii", L"--once", L"--coloring", L"pickover" });
        ASSERT_TRUE(asciiTrap.action == CliAction::ConsoleAscii);
        ASSERT_TRUE(asciiTrap.consoleOptions.start.coloringMode == ColoringMode::OrbitTrapCross);

        const auto imgDem = ParseMovieCli({ L"--export-image", L"dem.png", L"--coloring", L"distance" });
        ASSERT_TRUE(imgDem.action == CliAction::ExportImage);
        ASSERT_TRUE(imgDem.imageOptions.plan.view.coloringMode == ColoringMode::DistanceEstimate);

        FractalConfig cfg;
        cfg.coloringMode = ColoringMode::OrbitTrapRing;
        ColorTheme theme(PresetTheme::Inferno);
        const std::wstring jsonW = SerializeViewState(cfg, theme, 1.0f, 0.0f, false, 0xFF000000u);
        TempFile colorCfg(L".json");
        {
            std::ofstream out(colorCfg.path, std::ios::binary);
            const std::string utf8 = WideToUtf8Ascii(jsonW);
            out.write(utf8.data(), static_cast<std::streamsize>(utf8.size()));
        }
        const auto fromJson = ParseMovieCli({ L"--export-movie", L"c.mp4", L"--config", colorCfg.path.wstring() });
        ASSERT_TRUE(fromJson.action == CliAction::ExportMovie);
        ASSERT_TRUE(fromJson.options.plan.start.coloringMode == ColoringMode::OrbitTrapRing);

        const auto overridden = ParseMovieCli({ L"--export-movie", L"c.mp4", L"--config", colorCfg.path.wstring(), L"--coloring", L"stripe" });
        ASSERT_TRUE(overridden.action == CliAction::ExportMovie);
        ASSERT_TRUE(overridden.options.plan.start.coloringMode == ColoringMode::StripeAverage);

        ASSERT_TRUE(MovieCliUsage().find(L"--coloring") != std::wstring::npos);
        ASSERT_TRUE(MovieCliUsage().find(L"dem") != std::wstring::npos);
    }

    // --interior / --interior-coloring parses all modes for movie, image, and ASCII, and overrides JSON config.
    {
        const std::array<std::pair<const wchar_t*, InteriorColoringMode>, 4> intCases{{
            { L"solid", InteriorColoringMode::Solid },
            { L"atom-domain", InteriorColoringMode::AtomDomain },
            { L"min-z", InteriorColoringMode::MinOrbit },
            { L"interior-distance", InteriorColoringMode::InteriorDistance }
        }};
        for (const auto& [token, expected] : intCases)
        {
            const auto res = ParseMovieCli({ L"--export-movie", L"i.mp4", L"--interior", token });
            ASSERT_TRUE(res.action == CliAction::ExportMovie);
            ASSERT_TRUE(res.options.plan.start.interiorColoringMode == expected);
        }

        const auto imgInt = ParseMovieCli({ L"--export-image", L"i.png", L"--interior-coloring", L"period" });
        ASSERT_TRUE(imgInt.action == CliAction::ExportImage);
        ASSERT_TRUE(imgInt.imageOptions.plan.view.interiorColoringMode == InteriorColoringMode::AtomDomain);

        const auto asciiInt = ParseMovieCli({ L"--ascii", L"--once", L"--interior-mode", L"distance" });
        ASSERT_TRUE(asciiInt.action == CliAction::ConsoleAscii);
        ASSERT_TRUE(asciiInt.consoleOptions.start.interiorColoringMode == InteriorColoringMode::InteriorDistance);

        const auto badInt = ParseMovieCli({ L"--export-movie", L"i.mp4", L"--interior", L"invalid-style" });
        ASSERT_TRUE(badInt.action == CliAction::Error);

        FractalConfig cfg;
        cfg.interiorColoringMode = InteriorColoringMode::MinOrbit;
        ColorTheme theme(PresetTheme::Inferno);
        const std::wstring jsonW = SerializeViewState(cfg, theme, 1.0f, 0.0f, false, 0xFF000000u);
        TempFile intCfg(L".json");
        {
            std::ofstream out(intCfg.path, std::ios::binary);
            const std::string utf8 = WideToUtf8Ascii(jsonW);
            out.write(utf8.data(), static_cast<std::streamsize>(utf8.size()));
        }
        const auto fromJson = ParseMovieCli({ L"--export-movie", L"i.mp4", L"--config", intCfg.path.wstring() });
        ASSERT_TRUE(fromJson.action == CliAction::ExportMovie);
        ASSERT_TRUE(fromJson.options.plan.start.interiorColoringMode == InteriorColoringMode::MinOrbit);

        const auto overridden = ParseMovieCli({ L"--export-movie", L"i.mp4", L"--config", intCfg.path.wstring(), L"--interior", L"solid" });
        ASSERT_TRUE(overridden.action == CliAction::ExportMovie);
        ASSERT_TRUE(overridden.options.plan.start.interiorColoringMode == InteriorColoringMode::Solid);

        ASSERT_TRUE(MovieCliUsage().find(L"--interior") != std::wstring::npos);
    }

    // Malformed JSON config is rejected cleanly.
    MoviePlan plan;
    bool loadedIters = false;
    bool threw = false;
    try { ApplyViewStateJson("{ broken json", plan, loadedIters); }
    catch (const std::invalid_argument&) { threw = true; }
    ASSERT_TRUE(threw);
}

TEST_CASE(MovieCli, SplitsWindowsCommandLineWithQuotes)
{
    const auto args = SplitWindowsCommandLine(
        L"\"C:\\Program Files\\FractalStudio.exe\" --export-movie \"C:\\My Movies\\zoom out.mp4\" --bookmark \"Seahorse Valley\" --center-x -0.75");
    ASSERT_EQ(6u, args.size());
    ASSERT_TRUE(args[0] == L"--export-movie");
    ASSERT_TRUE(args[1] == L"C:\\My Movies\\zoom out.mp4");
    ASSERT_TRUE(args[2] == L"--bookmark");
    ASSERT_TRUE(args[3] == L"Seahorse Valley");
    ASSERT_TRUE(args[4] == L"--center-x");
    ASSERT_TRUE(args[5] == L"-0.75");

    const auto noArgs = SplitWindowsCommandLine(L"\"C:\\Program Files\\FractalStudio.exe\"");
    ASSERT_TRUE(noArgs.empty());
}

TEST_CASE(MovieCli, FormatsProgressStatsWithFramesZoomAndElapsedTime)
{
    MoviePlan plan;
    plan.fps = 30;
    plan.seconds = 10; // 300 frames
    plan.start.zoom = 1.0;
    plan.endZoom = 1.0e6;
    ASSERT_NEAR(1.0, plan.ZoomAt(0.0), 1e-12);
    ASSERT_NEAR(1.0e3, plan.ZoomAt(149.5), 1e-6);
    ASSERT_NEAR(1.0e6, plan.ZoomAt(299.0), 1e-6);

    MovieProgress planning{};
    planning.completed = 0;
    planning.total = 300;
    planning.planning = true;
    planning.elapsedSeconds = 1.2;
    planning.currentZoom = 1.0;
    const std::wstring planLine = FormatMovieCliProgressLine(planning, plan);
    ASSERT_TRUE(planLine.find(L"Planning auto-targets") != std::wstring::npos);
    ASSERT_TRUE(planLine.find(L"Frames: 0/300") != std::wstring::npos);
    ASSERT_TRUE(planLine.find(L"Zoom: 1.00x") != std::wstring::npos);
    ASSERT_TRUE(planLine.find(L"Elapsed: 00:00:01.2") != std::wstring::npos);

    // Planning labels adapt when an audio soundtrack is attached (audio-only vs. audio + auto-target)
    MoviePlan audioOnlyPlan = plan;
    audioOnlyPlan.audioPath = L"soundtrack.wav";
    audioOnlyPlan.autoRetarget = false;
    const std::wstring audioPlanLine = FormatMovieCliProgressLine(planning, audioOnlyPlan);
    ASSERT_TRUE(audioPlanLine.find(L"Analyzing audio soundtrack") != std::wstring::npos);

    MoviePlan audioAndTargetPlan = audioOnlyPlan;
    audioAndTargetPlan.autoRetarget = true;
    const std::wstring combinedPlanLine = FormatMovieCliProgressLine(planning, audioAndTargetPlan);
    ASSERT_TRUE(combinedPlanLine.find(L"Planning targets & audio") != std::wstring::npos);

    MovieProgress rendering{};
    rendering.completed = 150;
    rendering.total = 300;
    rendering.frameFraction = 0.0f;
    rendering.elapsedSeconds = 65.4;
    rendering.currentZoom = 15000.0;
    const std::wstring renderLine = FormatMovieCliProgressLine(rendering, plan);
    ASSERT_TRUE(renderLine.find(L"Frames: 150/300") != std::wstring::npos);
    ASSERT_TRUE(renderLine.find(L"50.0%") != std::wstring::npos);
    ASSERT_TRUE(renderLine.find(L"Zoom: 1.50e+04x") != std::wstring::npos);
    ASSERT_TRUE(renderLine.find(L"Elapsed: 00:01:05.4") != std::wstring::npos);

    MovieProgress finalizing{};
    finalizing.completed = 300;
    finalizing.total = 300;
    finalizing.elapsedSeconds = 120.0;
    finalizing.currentZoom = 1.0e6;
    const std::wstring finLine = FormatMovieCliProgressLine(finalizing, plan);
    ASSERT_TRUE(finLine.find(L"Finalizing MP4") != std::wstring::npos);
    ASSERT_TRUE(finLine.find(L"Frames: 300/300") != std::wstring::npos);
    ASSERT_TRUE(finLine.find(L"Zoom: 1.00e+06x") != std::wstring::npos);
    ASSERT_TRUE(finLine.find(L"Elapsed: 00:02:00.0") != std::wstring::npos);
}

TEST_CASE(MovieCli, EndToEndHeadlessExportWritesValidMovieAndReportsProgress)
{
    TempFile movieFile(L".mp4");
    const auto parsed = ParseMovieCli({
        L"--export-movie", movieFile.path.wstring(),
        L"--resolution", L"64x48",
        L"--fps", L"24",
        L"--duration", L"1",
        L"--center-x", L"-0.75",
        L"--center-y", L"0.0",
        L"--target-x", L"-0.73",
        L"--target-y", L"0.1",
        L"--start-zoom", L"1",
        L"--end-zoom", L"4",
        L"--iterations", L"128",
        L"--no-motion-smoothing"
    });
    ASSERT_TRUE(parsed.action == CliAction::ExportMovie);

    std::wostringstream out, err;
    const int exitCode = RunMovieExportCli(parsed.options, out, err, nullptr, false);
    ASSERT_EQ(0, exitCode);
    ASSERT_TRUE(err.str().empty());
    const std::wstring text = out.str();
    ASSERT_TRUE(text.find(L"Exporting zoom movie:") != std::wstring::npos);
    ASSERT_TRUE(text.find(L"Frames: 24/24") != std::wstring::npos);
    ASSERT_TRUE(text.find(L"Zoom: 4.00x") != std::wstring::npos);
    ASSERT_TRUE(text.find(L"Elapsed: ") != std::wstring::npos);
    ASSERT_TRUE(text.find(L"Export complete:") != std::wstring::npos);
    ASSERT_FALSE(ReadBytes(movieFile.path).empty());

    // Verify the exported MP4 decodes cleanly through Windows Media playback.
    const auto decoded = DecodePlayerFrame(movieFile.path, 64, 48);
    ASSERT_EQ(static_cast<size_t>(64 * 48), decoded.size());

    // Interactive console mode uses carriage-return in-place updates and reports stats.
    TempFile ttyFile(L".mp4");
    auto ttyOptions = parsed.options;
    ttyOptions.outputPath = ttyFile.path.wstring();
    std::wostringstream ttyOut, ttyErr;
    ASSERT_EQ(0, RunMovieExportCli(ttyOptions, ttyOut, ttyErr, nullptr, true));
    ASSERT_TRUE(ttyErr.str().empty());
    ASSERT_TRUE(ttyOut.str().find(L"\rFrames: ") != std::wstring::npos);
    ASSERT_TRUE(ttyOut.str().find(L"Frames: 24/24") != std::wstring::npos);
    ASSERT_TRUE(ttyOut.str().find(L"Zoom: 4.00x") != std::wstring::npos);
    ASSERT_TRUE(ttyOut.str().find(L"Elapsed: ") != std::wstring::npos);

    // Quiet mode suppresses stdout while still succeeding.
    TempFile quietFile(L".mp4");
    auto quietOptions = parsed.options;
    quietOptions.outputPath = quietFile.path.wstring();
    quietOptions.quiet = true;
    std::wostringstream qOut, qErr;
    ASSERT_EQ(0, RunMovieExportCli(quietOptions, qOut, qErr, nullptr, false));
    ASSERT_TRUE(qOut.str().empty());
    ASSERT_TRUE(qErr.str().empty());
    ASSERT_FALSE(ReadBytes(quietFile.path).empty());
}

TEST_CASE(MovieCli, EndToEndHeadlessExportCancellationPreservesExistingFile)
{
    TempFile movieFile(L".mp4");
    const std::string sentinel = "existing-movie-content";
    {
        std::ofstream f(movieFile.path, std::ios::binary);
        f.write(sentinel.data(), static_cast<std::streamsize>(sentinel.size()));
    }

    const auto parsed = ParseMovieCli({
        L"--export-movie", movieFile.path.wstring(),
        L"--resolution", L"128x96",
        L"--fps", L"30",
        L"--duration", L"10",
        L"--iterations", L"500"
    });
    ASSERT_TRUE(parsed.action == CliAction::ExportMovie);

    std::atomic<bool> cancel{ true };
    std::wostringstream out, err;
    const int exitCode = RunMovieExportCli(parsed.options, out, err, &cancel, false);
    ASSERT_EQ(130, exitCode);
    ASSERT_TRUE(err.str().find(L"canceled") != std::wstring::npos);
    ASSERT_TRUE(ReadBytes(movieFile.path) == sentinel);
}

TEST_CASE(MovieCli, EdgeCaseRegressionsHelpJuliaResetFloatBoundsAndJsonDepth)
{
    // --export-movie /? must display help instead of treating /? as an output filename.
    const auto helpParsed = ParseMovieCli({ L"--export-movie", L"/?" });
    ASSERT_TRUE(helpParsed.action == CliAction::ShowHelp);

    // --fractal julia must reset the camera to Julia's centered view rather than Mandelbrot (-0.75, 0).
    const auto juliaParsed = ParseMovieCli({ L"--export-movie", L"julia.mp4", L"--fractal", L"julia" });
    ASSERT_TRUE(juliaParsed.action == CliAction::ExportMovie);
    ASSERT_TRUE(juliaParsed.options.plan.start.juliaSet);
    ASSERT_NEAR(0.0, juliaParsed.options.plan.start.CenterX(), 1e-12);
    ASSERT_NEAR(0.0, juliaParsed.options.plan.start.CenterY(), 1e-12);

    // --frequency 1e-50 underflows to 0.0f and must be rejected during CLI parsing.
    const auto underflowFreq = ParseMovieCli({ L"--export-movie", L"out.mp4", L"--frequency", L"1e-50" });
    ASSERT_TRUE(underflowFreq.action == CliAction::Error);

    // --frequency 1e100 overflows float to +inf and must be rejected.
    const auto overflowFreq = ParseMovieCli({ L"--export-movie", L"out.mp4", L"--frequency", L"1e100" });
    ASSERT_TRUE(overflowFreq.action == CliAction::Error);

    // Deeply nested JSON config must fail cleanly with a nesting depth error instead of overflowing the stack.
    TempFile deepJson(L".json");
    {
        std::string nested(100, '[');
        nested += std::string(100, ']');
        std::ofstream f(deepJson.path, std::ios::binary);
        f.write(nested.data(), static_cast<std::streamsize>(nested.size()));
    }
    const auto deepParsed = ParseMovieCli({ L"--export-movie", L"out.mp4", L"--config", deepJson.path.wstring() });
    ASSERT_TRUE(deepParsed.action == CliAction::Error);
}

TEST_CASE(MovieCli, ConsoleLauncherBuildsSiblingExePathAndForwardsRawArguments)
{
    using namespace Fractal::CliLauncher;

    ASSERT_TRUE(BuildSiblingExePath(L"C:\\Users\\demo\\FractalStudio.com") == L"C:\\Users\\demo\\FractalStudio.exe");
    ASSERT_TRUE(BuildSiblingExePath(L"C:/Program Files/Fractal App/FractalStudio.com") == L"C:/Program Files/Fractal App/FractalStudio.exe");
    ASSERT_TRUE(BuildSiblingExePath(L"FractalStudio.com") == L"FractalStudio.exe");

    ASSERT_TRUE(ExtractCommandLineArguments(L"FractalStudio.com --help") == L"--help");
    ASSERT_TRUE(ExtractCommandLineArguments(L"\"C:\\Program Files\\FractalStudio.com\"   --bookmark \"Seahorse Valley\" --zoom 10")
        == L"--bookmark \"Seahorse Valley\" --zoom 10");
    ASSERT_TRUE(ExtractCommandLineArguments(L"\"C:\\Apps\\FractalStudio.com\"") == L"");
    ASSERT_TRUE(ExtractCommandLineArguments(L"  FractalStudio.com   \t ") == L"");
    ASSERT_TRUE(ExtractCommandLineArguments(L"") == L"");

    ASSERT_FALSE(ShouldWaitForChild(L""));
    ASSERT_TRUE(ShouldWaitForChild(L"--help"));

    ASSERT_TRUE(BuildChildCommandLine(L"C:\\Program Files\\FractalStudio.exe", L"")
        == L"\"C:\\Program Files\\FractalStudio.exe\"");
    ASSERT_TRUE(BuildChildCommandLine(L"C:\\Program Files\\FractalStudio.exe", L"--ascii --once")
        == L"\"C:\\Program Files\\FractalStudio.exe\" --ascii --once");
}

TEST_CASE(MovieCli, JsonConfigRejectsOverflowAndRetainsSubDoubleUnderflow)
{
    for (const char* overflowJson : {
        R"({"phaseOffset": 1e400})",
        R"({"phaseOffset": -1e400})",
        R"({"lightAzimuth": 1e999999999})",
        R"({"phaseOffset": 0.000001e500})"
    })
    {
        MoviePlan plan;
        bool loadedIters = false;
        bool threw = false;
        try
        {
            ApplyViewStateJson(overflowJson, plan, loadedIters);
        }
        catch (const std::invalid_argument&)
        {
            threw = true;
        }
        ASSERT_TRUE(threw);
    }

    // Sub-double underflow (e.g., 1e-350) must remain accepted and retain BigFloat precision.
    MoviePlan underflowPlan;
    bool loadedUnderflowIters = false;
    ApplyViewStateJson(R"({"centerX": 1e-350, "centerY": -1e-350})", underflowPlan, loadedUnderflowIters);
    ASSERT_FALSE(underflowPlan.start.hpCenterX.IsZero());
    ASSERT_FALSE(underflowPlan.start.hpCenterX.sign);
    ASSERT_FALSE(underflowPlan.start.hpCenterY.IsZero());
    ASSERT_TRUE(underflowPlan.start.hpCenterY.sign);

    // >1M-digit mantissas must still classify overflow vs. underflow accurately.
    {
        std::string hugeOverflow = R"({"phaseOffset": 0.)";
        hugeOverflow.append(1'000'005u, '0');
        hugeOverflow += "1e10000000}";
        MoviePlan plan;
        bool loadedIters = false;
        bool threw = false;
        try
        {
            ApplyViewStateJson(hugeOverflow, plan, loadedIters);
        }
        catch (const std::invalid_argument&)
        {
            threw = true;
        }
        ASSERT_TRUE(threw);
    }
    {
        std::string hugeUnderflow = R"({"phaseOffset": 1)";
        hugeUnderflow.append(1'000'005u, '0');
        hugeUnderflow += "e-10000000}";
        MoviePlan plan;
        plan.palette.phaseOffset = 0.75f;
        bool loadedIters = false;
        ApplyViewStateJson(hugeUnderflow, plan, loadedIters);
        ASSERT_NEAR(0.0f, plan.palette.phaseOffset, 1e-6f);
    }
}

TEST_CASE(MovieCli, Phase2ARegressionsEvenDimsFractalResetAndFlagPrecedence)
{
    // 1. Odd dimensions rejected for --export-movie (4:2:0 video) but allowed for --export-image.
    ASSERT_TRUE(ParseMovieCli({ L"--export-movie", L"out.mp4", L"--resolution", L"641x480" }).action == CliAction::Error);
    ASSERT_TRUE(ParseMovieCli({ L"--export-movie", L"out.mp4", L"--width", L"640", L"--height", L"481" }).action == CliAction::Error);
    const auto oddImage = ParseMovieCli({ L"--export-image", L"out.png", L"--width", L"641", L"--height", L"481" });
    ASSERT_TRUE(oddImage.action == CliAction::ExportImage);
    ASSERT_EQ(641, oddImage.imageOptions.plan.width);
    ASSERT_EQ(481, oddImage.imageOptions.plan.height);

    // 2. Subsequent --fractal clears prior implied Julia state (and overrides Julia loaded from --config).
    const auto resetMandel = ParseMovieCli({ L"--export-movie", L"m.mp4", L"--fractal", L"julia", L"--fractal", L"mandelbrot" });
    ASSERT_TRUE(resetMandel.action == CliAction::ExportMovie);
    ASSERT_FALSE(resetMandel.options.plan.start.juliaSet);
    ASSERT_TRUE(resetMandel.options.plan.start.fractalType == FractalType::Mandelbrot);

    const auto resetNewton = ParseMovieCli({ L"--export-movie", L"n.mp4", L"--fractal", L"julia", L"--fractal", L"newton" });
    ASSERT_TRUE(resetNewton.action == CliAction::ExportMovie);
    ASSERT_FALSE(resetNewton.options.plan.start.juliaSet);
    ASSERT_TRUE(resetNewton.options.plan.start.fractalType == FractalType::Newton);

    TempFile juliaCfg(L".json");
    {
        const std::string json = R"({"fractalType":"Julia","juliaParameterX":-0.7,"juliaParameterY":0.27})";
        std::ofstream f(juliaCfg.path, std::ios::binary);
        f.write(json.data(), static_cast<std::streamsize>(json.size()));
    }
    const auto cfgOverride = ParseMovieCli({ L"--export-movie", L"n.mp4", L"--config", juliaCfg.path.wstring(), L"--fractal", L"newton" });
    ASSERT_TRUE(cfgOverride.action == CliAction::ExportMovie);
    ASSERT_FALSE(cfgOverride.options.plan.start.juliaSet);
    ASSERT_TRUE(cfgOverride.options.plan.start.fractalType == FractalType::Newton);

    // 3. Last-flag-wins precedence between --resolution and --width/--height.
    const auto widthThenRes = ParseMovieCli({ L"--export-movie", L"a.mp4", L"--width", L"640", L"--resolution", L"1080p" });
    ASSERT_TRUE(widthThenRes.action == CliAction::ExportMovie);
    ASSERT_EQ(1920, widthThenRes.options.plan.width);
    ASSERT_EQ(1080, widthThenRes.options.plan.height);

    const auto resThenWidth = ParseMovieCli({ L"--export-movie", L"a.mp4", L"--resolution", L"1080p", L"--width", L"640" });
    ASSERT_TRUE(resThenWidth.action == CliAction::ExportMovie);
    ASSERT_EQ(640, resThenWidth.options.plan.width);
    ASSERT_EQ(1080, resThenWidth.options.plan.height);
}

TEST_CASE(MovieCli, CliLoadsEmbeddedConfigFromExportedPngWithOverrides)
{
    // Export a PNG with embedded ViewState metadata.
    ViewState src{};
    src.config.fractalType = FractalType::Tricorn;
    src.config.SetCenter(BigFloat("-0.351234567890123456"), BigFloat("0.625987654321098765"));
    src.config.zoom = 128.0;
    src.config.maxIterations = 900;
    src.config.coloringMode = ColoringMode::StripeAverage;
    src.palette.theme.SetPreset(PresetTheme::Cyberpunk);
    src.palette.histogramEqualize = true;

    TempFile metaPng(L".png");
    const std::vector<uint32_t> px(16, 0xFF334455u);
    WritePngFile(metaPng.path.wstring(), 4, 4, px.data(), SerializeViewStateUtf8(src));

    // Load directly via --config <exported.png> and override theme via CLI flag.
    const auto parsed = ParseMovieCli({
        L"--export-image", L"reexport.png",
        L"--config", metaPng.path.wstring(),
        L"--theme", L"viridis"
    });
    ASSERT_TRUE(parsed.action == CliAction::ExportImage);
    ASSERT_TRUE(parsed.imageOptions.plan.view.fractalType == FractalType::Tricorn);
    ASSERT_NEAR(128.0, parsed.imageOptions.plan.view.zoom, 1e-9);
    ASSERT_EQ(900, parsed.imageOptions.plan.view.maxIterations);
    ASSERT_TRUE(parsed.imageOptions.plan.view.coloringMode == ColoringMode::StripeAverage);
    ASSERT_TRUE(parsed.imageOptions.plan.palette.histogramEqualize);
    ASSERT_TRUE(parsed.imageOptions.plan.palette.theme.CurrentPreset() == PresetTheme::Viridis);
    ASSERT_LT(std::abs((parsed.imageOptions.plan.view.hpCenterX - src.config.hpCenterX).ToDouble()), 1e-16);
    ASSERT_LT(std::abs((parsed.imageOptions.plan.view.hpCenterY - src.config.hpCenterY).ToDouble()), 1e-16);

    // Plain PNG without embedded metadata fails cleanly with CliAction::Error.
    TempFile plainPng(L".png");
    WritePngFile(plainPng.path.wstring(), 4, 4, px.data());
    const auto missing = ParseMovieCli({
        L"--export-image", L"out.png",
        L"--config", plainPng.path.wstring()
    });
    ASSERT_TRUE(missing.action == CliAction::Error);
    ASSERT_FALSE(missing.errorMessage.empty());
}

TEST_CASE(MovieCli, ParsesInterpolationAndExternalPaletteFileFlags)
{
    const std::wstring usage = MovieCliUsage();
    ASSERT_TRUE(usage.find(L"--interpolation") != std::wstring::npos);
    ASSERT_TRUE(usage.find(L"--palette-file") != std::wstring::npos);

    TempFile mapFile(L".map");
    {
        std::ofstream f(mapFile.path, std::ios::binary);
        f << "255 0 0\n0 255 0\n0 0 255\n";
    }

    TempFile ugrFile(L".ugr");
    {
        std::ofstream f(ugrFile.path, std::ios::binary);
        f << "Sunset {\n"
          << "gradient:\n"
          << "  title=\"Sunset\" smooth=no\n"
          << "  index=0 color=255\n"
          << "  index=200 color=65535\n"
          << "  index=399 color=16711680\n"
          << "}\n";
    }

    // Movie export with --palette-file and --interpolation oklch
    const auto movieOk = ParseMovieCli({
        L"--export-movie", L"pal.mp4",
        L"--theme", L"inferno",
        L"--palette-file", mapFile.path.wstring(),
        L"--interpolation", L"oklch"
    });
    ASSERT_TRUE(movieOk.action == CliAction::ExportMovie);
    ASSERT_TRUE(movieOk.options.plan.palette.theme.CurrentPreset() == PresetTheme::Custom);
    ASSERT_EQ(static_cast<size_t>(3), movieOk.options.plan.palette.theme.Stops().size());
    ASSERT_TRUE(movieOk.options.plan.palette.theme.Interpolation() == GradientInterpolation::OkLch);
    ASSERT_EQ(255, movieOk.options.plan.palette.theme.Stops().front().r);
    ASSERT_EQ(255, movieOk.options.plan.palette.theme.Stops().back().b);

    // Last-flag-wins precedence: --palette followed by --theme viridis selects Viridis while preserving --interpolation oklab.
    const auto themeWins = ParseMovieCli({
        L"--export-image", L"out.png",
        L"--palette", ugrFile.path.wstring(),
        L"--theme", L"viridis",
        L"--interpolation", L"oklab"
    });
    ASSERT_TRUE(themeWins.action == CliAction::ExportImage);
    ASSERT_TRUE(themeWins.imageOptions.plan.palette.theme.CurrentPreset() == PresetTheme::Viridis);
    ASSERT_TRUE(themeWins.imageOptions.plan.palette.theme.Interpolation() == GradientInterpolation::OkLab);

    // Image export loading Ultra Fractal .ugr via --palette alias (3 nodes + cyclic closure at 1.0).
    const auto imageUgr = ParseMovieCli({
        L"--export-image", L"out.png",
        L"--palette", ugrFile.path.wstring()
    });
    ASSERT_TRUE(imageUgr.action == CliAction::ExportImage);
    ASSERT_TRUE(imageUgr.imageOptions.plan.palette.theme.CurrentPreset() == PresetTheme::Custom);
    ASSERT_EQ(static_cast<size_t>(4), imageUgr.imageOptions.plan.palette.theme.Stops().size());
    ASSERT_EQ(255, imageUgr.imageOptions.plan.palette.theme.Stops()[0].r);
    ASSERT_EQ(0, imageUgr.imageOptions.plan.palette.theme.Stops()[0].b);
    ASSERT_EQ(0, imageUgr.imageOptions.plan.palette.theme.Stops()[2].r);
    ASSERT_EQ(255, imageUgr.imageOptions.plan.palette.theme.Stops()[2].b);
    ASSERT_NEAR(1.0f, imageUgr.imageOptions.plan.palette.theme.Stops()[3].position, 1e-5f);
    ASSERT_EQ(255, imageUgr.imageOptions.plan.palette.theme.Stops()[3].r);

    // JSON palette library file via --palette-file preserves stops and OKLab interpolation.
    TempFile palJsonFile(L".json");
    {
        std::ofstream f(palJsonFile.path, std::ios::binary);
        f << R"({"schemaVersion":1,"palettes":[{"name":"LabTest","interpolation":"oklab","stops":[{"position":0,"r":12,"g":34,"b":56},{"position":1,"r":210,"g":190,"b":170}]}]})";
    }
    const auto jsonPal = ParseMovieCli({
        L"--export-image", L"out.png",
        L"--palette-file", palJsonFile.path.wstring()
    });
    ASSERT_TRUE(jsonPal.action == CliAction::ExportImage);
    ASSERT_TRUE(jsonPal.imageOptions.plan.palette.theme.CurrentPreset() == PresetTheme::Custom);
    ASSERT_TRUE(jsonPal.imageOptions.plan.palette.theme.Interpolation() == GradientInterpolation::OkLab);
    ASSERT_EQ(static_cast<size_t>(2), jsonPal.imageOptions.plan.palette.theme.Stops().size());
    ASSERT_EQ(12, jsonPal.imageOptions.plan.palette.theme.Stops()[0].r);
    ASSERT_EQ(210, jsonPal.imageOptions.plan.palette.theme.Stops()[1].r);

    // --config interpolation overridden by explicit --interpolation flag.
    TempFile cfgFile(L".json");
    {
        std::ofstream f(cfgFile.path, std::ios::binary);
        f << R"({"fractalType":"Mandelbrot","interpolation":"oklab"})";
    }
    const auto cfgOverride = ParseMovieCli({
        L"--export-image", L"out.png",
        L"--config", cfgFile.path.wstring(),
        L"--interpolation", L"oklch"
    });
    ASSERT_TRUE(cfgOverride.action == CliAction::ExportImage);
    ASSERT_TRUE(cfgOverride.imageOptions.plan.palette.theme.Interpolation() == GradientInterpolation::OkLch);

    // --ascii mode accepts shared --palette-file and --interpolation flags.
    const auto asciiPal = ParseMovieCli({
        L"--ascii", L"--once",
        L"--palette-file", mapFile.path.wstring(),
        L"--interpolation", L"oklab"
    });
    ASSERT_TRUE(asciiPal.action == CliAction::ConsoleAscii);
    ASSERT_TRUE(asciiPal.consoleOptions.palette.theme.CurrentPreset() == PresetTheme::Custom);
    ASSERT_EQ(static_cast<size_t>(3), asciiPal.consoleOptions.palette.theme.Stops().size());
    ASSERT_TRUE(asciiPal.consoleOptions.palette.theme.Interpolation() == GradientInterpolation::OkLab);

    // Invalid interpolation value returns CliAction::Error.
    const auto badInterp = ParseMovieCli({
        L"--export-image", L"out.png",
        L"--interpolation", L"invalid-space"
    });
    ASSERT_TRUE(badInterp.action == CliAction::Error);
    ASSERT_FALSE(badInterp.errorMessage.empty());
}

TEST_CASE(MovieCli, ParsesAudioSoundtrackFlagsAndValidatesConflicts)
{
    // Usage text documents audio soundtrack options
    const std::wstring usage = MovieCliUsage();
    ASSERT_TRUE(usage.find(L"--audio") != std::wstring::npos);
    ASSERT_TRUE(usage.find(L"--audio-preset") != std::wstring::npos);
    ASSERT_TRUE(usage.find(L"--match-audio-duration") != std::wstring::npos);

    // Create a valid 3.2-second temporary WAV file to exercise --match-audio-duration
    TempFile wavFile(L".wav");
    {
        DecodedAudioTrack track;
        track.sampleRate = 48000;
        track.channels = 2;
        track.interleavedPcm.assign(static_cast<size_t>(48000 * 3.2) * 2, 0.1f);
        WriteWavPcm(wavFile.path.wstring(), track);
    }

    const auto parsed = ParseMovieCli({
        L"--export-movie", L"beat.mp4",
        L"--audio", wavFile.path.wstring(),
        L"--audio-offset", L"0.5",
        L"--audio-preset", L"relief-sculpt",
        L"--audio-sensitivity", L"1.8",
        L"--audio-smoothing", L"0.6",
        L"--match-audio-duration"
    });
    ASSERT_TRUE(parsed.action == CliAction::ExportMovie);
    const MoviePlan& p = parsed.options.plan;
    ASSERT_TRUE(p.HasAudioTrack());
    ASSERT_TRUE(p.audioPath == wavFile.path.wstring());
    ASSERT_NEAR(0.5, p.audioStartOffsetSeconds, 1e-9);
    ASSERT_TRUE(p.audioReactEnabled);
    ASSERT_TRUE(p.audioMuxEnabled);
    ASSERT_TRUE(p.audioReactivity.preset == AudioReactivityPreset::ReliefSculpt);
    ASSERT_NEAR(1.8f, p.audioReactivity.sensitivity, 1e-5f);
    ASSERT_NEAR(0.6f, p.audioReactivity.smoothing, 1e-5f);
    // Remaining duration = ceil(3.2 - 0.5) = 3 seconds, and default endZoom updates accordingly (2^3 = 8x)
    ASSERT_EQ(3, p.seconds);
    ASSERT_NEAR(std::exp2(3.0), p.endZoom, 1e-9);

    // --audio-no-react keeps audio muxing only; --audio-no-mux keeps reactivity only
    const auto muxOnly = ParseMovieCli({
        L"--export-movie", L"mux.mp4",
        L"--audio", wavFile.path.wstring(),
        L"--audio-no-react",
        L"--duration", L"2"
    });
    ASSERT_TRUE(muxOnly.action == CliAction::ExportMovie);
    ASSERT_FALSE(muxOnly.options.plan.audioReactEnabled);
    ASSERT_TRUE(muxOnly.options.plan.audioMuxEnabled);

    const auto reactOnly = ParseMovieCli({
        L"--export-movie", L"react.mp4",
        L"--audio", wavFile.path.wstring(),
        L"--audio-no-mux",
        L"--duration", L"2"
    });
    ASSERT_TRUE(reactOnly.action == CliAction::ExportMovie);
    ASSERT_TRUE(reactOnly.options.plan.audioReactEnabled);
    ASSERT_FALSE(reactOnly.options.plan.audioMuxEnabled);

    // Invalid and conflicting audio and cross-mode arguments must be rejected cleanly
    const std::vector<std::vector<std::wstring>> invalidAudioCases = {
        { L"--export-movie", L"a.mp4", L"--audio-preset", L"beat-pulse" }, // missing --audio
        { L"--export-movie", L"a.mp4", L"--audio-offset", L"1.0" },        // missing --audio
        { L"--export-movie", L"a.mp4", L"--match-audio-duration" },        // missing --audio
        { L"--export-movie", L"a.mp4", L"--audio", wavFile.path.wstring(), L"--audio-no-react", L"--audio-no-mux" },
        { L"--export-movie", L"a.mp4", L"--audio", wavFile.path.wstring(), L"--duration", L"5", L"--match-audio-duration" },
        { L"--export-movie", L"a.mp4", L"--audio", wavFile.path.wstring(), L"--audio-offset", L"-1" },
        { L"--export-movie", L"a.mp4", L"--audio", wavFile.path.wstring(), L"--audio-offset", L"3.0", L"--match-audio-duration" },
        { L"--export-movie", L"a.mp4", L"--audio", L"C:\\does-not-exist-fractal-audio.wav", L"--match-audio-duration" },
        { L"--export-movie", L"a.mp4", L"--audio", wavFile.path.wstring(), L"--audio-preset", L"nonexistent" },
        { L"--export-movie", L"a.mp4", L"--audio", wavFile.path.wstring(), L"--audio-preset", L"custom" },
        { L"--export-movie", L"a.mp4", L"--audio", wavFile.path.wstring(), L"--audio-sensitivity", L"9.0" },
        { L"--export-movie", L"a.mp4", L"--audio", wavFile.path.wstring(), L"--audio-smoothing", L"0.99" },
        { L"--export-image", L"a.png", L"--audio", wavFile.path.wstring() },
        { L"--ascii", L"--once", L"--audio", wavFile.path.wstring() },
        { L"--export-movie", L"a.mp4", L"--export-image", L"a.png" },
        { L"--export-movie", L"a.mp4", L"--ascii" },
        { L"--export-image", L"a.png", L"--ascii" },
        { L"--export-image", L"a.png", L"--fps", L"30" },
        { L"--export-image", L"a.png", L"--duration", L"10" },
        { L"--export-movie", L"a.mp4", L"--cols", L"80" }
    };
    for (const auto& args : invalidAudioCases)
    {
        const auto res = ParseMovieCli(args);
        ASSERT_TRUE(res.action == CliAction::Error);
        ASSERT_FALSE(res.errorMessage.empty());
    }
}

