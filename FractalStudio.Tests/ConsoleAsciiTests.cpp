#include "pch.h"
#include "TestHarness.h"
#include "ConsoleAscii.h"
#include "ConsoleTerminal.h"
#include "MovieCli.h"
#include "ViewState.h"
#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace Fractal;

namespace
{
    std::string StripAnsiEscapes(const std::string& input)
    {
        std::string out;
        out.reserve(input.size());
        for (size_t i = 0; i < input.size(); ++i)
        {
            if (input[i] == '\x1b' && i + 1 < input.size() && input[i + 1] == '[')
            {
                i += 2;
                while (i < input.size() && !((input[i] >= 'A' && input[i] <= 'Z') || (input[i] >= 'a' && input[i] <= 'z')))
                {
                    ++i;
                }
                continue;
            }
            out.push_back(input[i]);
        }
        return out;
    }

    std::vector<std::string> SplitLines(const std::string& text)
    {
        std::vector<std::string> lines;
        size_t pos = 0;
        while (pos < text.size())
        {
            const size_t nl = text.find('\n', pos);
            if (nl == std::string::npos)
            {
                lines.push_back(text.substr(pos));
                break;
            }
            lines.push_back(text.substr(pos, nl - pos));
            pos = nl + 1;
        }
        return lines;
    }

    struct TempJsonFile
    {
        std::filesystem::path path;
        TempJsonFile()
        {
            static std::atomic<uint64_t> seq{};
            path = std::filesystem::temp_directory_path() /
                (L"fractal-ascii-test-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(++seq) + L".json");
        }
        ~TempJsonFile()
        {
            std::error_code ignored;
            std::filesystem::remove(path, ignored);
        }
    };
}

TEST_CASE(ConsoleAscii, ParsesDefaultsAliasesAndUsageText)
{
    const std::wstring usage = MovieCliUsage();
    ASSERT_TRUE(usage.find(L"--ascii") != std::wstring::npos);
    ASSERT_TRUE(usage.find(L"--auto-zoom") != std::wstring::npos);
    ASSERT_TRUE(usage.find(L"--charset") != std::wstring::npos);

    const auto a = ParseMovieCli({ L"--ascii" });
    ASSERT_TRUE(a.action == CliAction::ConsoleAscii);
    ASSERT_EQ(0, a.consoleOptions.cols);
    ASSERT_EQ(0, a.consoleOptions.rows);
    ASSERT_NEAR(DefaultConsoleCharAspect, a.consoleOptions.charAspect, 1e-12);
    ASSERT_EQ(DefaultConsoleFps, a.consoleOptions.fps);
    ASSERT_TRUE(a.consoleOptions.charsetPreset == AsciiCharsetPreset::Standard);
    ASSERT_TRUE(a.consoleOptions.colorMode == AsciiColorMode::Auto);
    ASSERT_TRUE(a.consoleOptions.showHud);
    ASSERT_FALSE(a.consoleOptions.autoZoom);
    ASSERT_TRUE(a.consoleOptions.zoomIn);
    ASSERT_FALSE(a.consoleOptions.autoTarget);
    ASSERT_FALSE(a.consoleOptions.useGpu);
    ASSERT_TRUE(a.consoleOptions.autoScaleIterations);
    ASSERT_NEAR(1.0, a.consoleOptions.start.zoom, 1e-12);

    const auto gpuOpt = ParseMovieCli({ L"--ascii", L"--gpu" });
    ASSERT_TRUE(gpuOpt.action == CliAction::ConsoleAscii);
    ASSERT_TRUE(gpuOpt.consoleOptions.useGpu);
    ASSERT_TRUE(gpuOpt.consoleOptions.autoScaleIterations);
    ASSERT_NEAR(1.0, gpuOpt.consoleOptions.start.zoom, 1e-12);

    const auto b = ParseMovieCli({ L"--console" });
    ASSERT_TRUE(b.action == CliAction::ConsoleAscii);
}

TEST_CASE(ConsoleAscii, ParsesAllConsoleOptionsSharedViewFlagsAndConfigJson)
{
    const std::wstring deepX = L"-0.743643887037158704752191506114774";
    const std::wstring deepY = L"0.131825904205311970493132056385139";

    const auto parsed = ParseMovieCli({
        L"--ascii",
        L"--auto-zoom",
        L"--auto-target",
        L"--seed", L"1337",
        L"--fractal", L"burning-ship",
        L"--center-x", deepX,
        L"--center-y", deepY,
        L"--start-zoom", L"4.0",
        L"--end-zoom", L"4000",
        L"--zoom-speed", L"2.5",
        L"--cols", L"120",
        L"--rows", L"40",
        L"--char-aspect", L"1.8",
        L"--charset", L" .oO@#",
        L"--color", L"256",
        L"--fps", L"20",
        L"--duration", L"15",
        L"--frames", L"300",
        L"--iterations", L"800",
        L"--no-smooth",
        L"--cpu",
        L"--theme", L"inferno",
        L"--frequency", L"1.5",
        L"--phase", L"0.2",
        L"--invert",
        L"--interior-color", L"#102030",
        L"--no-hud"
    });
    ASSERT_TRUE(parsed.action == CliAction::ConsoleAscii);
    const ConsoleAsciiOptions& o = parsed.consoleOptions;
    ASSERT_TRUE(o.autoZoom);
    ASSERT_TRUE(o.autoTarget);
    ASSERT_EQ(1337ull, o.targetSeed);
    ASSERT_TRUE(o.start.fractalType == FractalType::BurningShip);
    BigFloat expectedDeepX, expectedDeepY;
    ASSERT_TRUE(BigFloat::TryParse(deepX, expectedDeepX));
    ASSERT_TRUE(BigFloat::TryParse(deepY, expectedDeepY));
    ASSERT_LT((o.start.hpCenterX - expectedDeepX).Abs().ToDouble(), 1e-30);
    ASSERT_LT((o.start.hpCenterY - expectedDeepY).Abs().ToDouble(), 1e-30);
    ASSERT_NEAR(4.0, o.start.zoom, 1e-12);
    ASSERT_TRUE(o.endZoom.has_value());
    ASSERT_NEAR(4000.0, *o.endZoom, 1e-9);
    ASSERT_TRUE(o.zoomIn);
    ASSERT_NEAR(2.5, o.zoomSpeed, 1e-12);
    ASSERT_EQ(120, o.cols);
    ASSERT_EQ(40, o.rows);
    ASSERT_NEAR(1.8, o.charAspect, 1e-12);
    ASSERT_TRUE(o.charsetPreset == AsciiCharsetPreset::Custom);
    ASSERT_TRUE(o.customCharset == " .oO@#");
    ASSERT_TRUE(o.colorMode == AsciiColorMode::Ansi256);
    ASSERT_EQ(20, o.fps);
    ASSERT_EQ(15, o.maxDurationSeconds);
    ASSERT_EQ(300, o.maxFrames);
    ASSERT_EQ(800, o.start.maxIterations);
    ASSERT_FALSE(o.autoScaleIterations);
    ASSERT_FALSE(o.start.smooth);
    ASSERT_FALSE(o.useGpu);
    ASSERT_TRUE(o.palette.theme.CurrentPreset() == PresetTheme::Inferno);
    ASSERT_NEAR(1.5f, o.palette.frequency, 1e-6f);
    ASSERT_NEAR(0.2f, o.palette.phaseOffset, 1e-6f);
    ASSERT_TRUE(o.palette.invert);
    ASSERT_EQ(0xFF102030u, o.palette.interiorColor);
    ASSERT_FALSE(o.showHud);

    // Implied auto-zoom when --auto-target or --end-zoom is specified without --no-auto-zoom.
    const auto implied = ParseMovieCli({ L"--ascii", L"--auto-target" });
    ASSERT_TRUE(implied.action == CliAction::ConsoleAscii);
    ASSERT_TRUE(implied.consoleOptions.autoZoom);
    ASSERT_TRUE(implied.consoleOptions.autoTarget);

    // Explicit --no-auto-zoom starts paused even with --auto-target.
    const auto paused = ParseMovieCli({ L"--ascii", L"--auto-target", L"--no-auto-zoom" });
    ASSERT_TRUE(paused.action == CliAction::ConsoleAscii);
    ASSERT_FALSE(paused.consoleOptions.autoZoom);
    ASSERT_TRUE(paused.consoleOptions.autoTarget);

    // Zooming out inferred from --end-zoom < --start-zoom.
    const auto zoomOut = ParseMovieCli({ L"--ascii", L"--start-zoom", L"100", L"--end-zoom", L"2" });
    ASSERT_TRUE(zoomOut.action == CliAction::ConsoleAscii);
    ASSERT_TRUE(zoomOut.consoleOptions.autoZoom);
    ASSERT_FALSE(zoomOut.consoleOptions.zoomIn);

    // Loading a SerializeViewState JSON config file works seamlessly in --ascii mode.
    FractalConfig cfg;
    cfg.fractalType = FractalType::Tricorn;
    cfg.SetCenter(-0.25, 0.5);
    cfg.zoom = 12.0;
    cfg.maxIterations = 900;
    ColorTheme theme(PresetTheme::Cyberpunk);
    const std::wstring jsonW = SerializeViewState(cfg, theme, 2.0f, 0.4f, true, 0xFF010203u);
    TempJsonFile tempCfg;
    {
        const int utf8Len = WideCharToMultiByte(CP_UTF8, 0, jsonW.data(), static_cast<int>(jsonW.size()), nullptr, 0, nullptr, nullptr);
        ASSERT_GT(utf8Len, 0);
        std::string utf8(static_cast<size_t>(utf8Len), '\0');
        ASSERT_EQ(utf8Len, WideCharToMultiByte(CP_UTF8, 0, jsonW.data(), static_cast<int>(jsonW.size()), utf8.data(), utf8Len, nullptr, nullptr));
        std::ofstream f(tempCfg.path, std::ios::binary);
        f.write(utf8.data(), static_cast<std::streamsize>(utf8.size()));
    }

    const auto fromJson = ParseMovieCli({
        L"--ascii",
        L"--config", tempCfg.path.wstring(),
        L"--once",
        L"--width", L"80",
        L"--height", L"24"
    });
    ASSERT_TRUE(fromJson.action == CliAction::ConsoleAscii);
    ASSERT_TRUE(fromJson.consoleOptions.start.fractalType == FractalType::Tricorn);
    ASSERT_NEAR(-0.25, fromJson.consoleOptions.start.CenterX(), 1e-12);
    ASSERT_NEAR(0.5, fromJson.consoleOptions.start.CenterY(), 1e-12);
    ASSERT_NEAR(12.0, fromJson.consoleOptions.start.zoom, 1e-12);
    ASSERT_EQ(900, fromJson.consoleOptions.start.maxIterations);
    ASSERT_TRUE(fromJson.consoleOptions.palette.theme.CurrentPreset() == PresetTheme::Cyberpunk);
    ASSERT_NEAR(2.0f, fromJson.consoleOptions.palette.frequency, 1e-5f);
    ASSERT_NEAR(0.4f, fromJson.consoleOptions.palette.phaseOffset, 1e-5f);
    ASSERT_TRUE(fromJson.consoleOptions.palette.invert);
    ASSERT_EQ(0xFF010203u, fromJson.consoleOptions.palette.interiorColor);
    ASSERT_EQ(80, fromJson.consoleOptions.cols);
    ASSERT_EQ(24, fromJson.consoleOptions.rows);
    ASSERT_TRUE(fromJson.consoleOptions.once);
    ASSERT_FALSE(fromJson.consoleOptions.autoZoom);
}

TEST_CASE(ConsoleAscii, RejectsInvalidAndConflictingArguments)
{
    const std::vector<std::vector<std::wstring>> invalidCases = {
        { L"--ascii", L"--export-movie", L"out.mp4" },
        { L"--ascii", L"--codec", L"hevc" },
        { L"--ascii", L"--resolution", L"1080p" },
        { L"--ascii", L"--motion-smoothing" },
        { L"--ascii", L"-o", L"out.mp4" },
        { L"--export-movie", L"out.mp4", L"--auto-zoom" },
        { L"--export-movie", L"out.mp4", L"--charset", L"dense" },
        { L"--export-movie", L"out.mp4", L"--no-color" },
        { L"--export-movie", L"out.mp4", L"--cols", L"80" },
        { L"--ascii", L"--once", L"--auto-zoom" },
        { L"--ascii", L"--once", L"--frames", L"5" },
        { L"--ascii", L"--once", L"--duration", L"5" },
        { L"--ascii", L"--auto-target", L"--direction", L"out" },
        { L"--ascii", L"--auto-target", L"--target-x", L"0" },
        { L"--ascii", L"--auto-target", L"--julia", L"-0.75,0.1" },
        { L"--ascii", L"--start-zoom", L"10", L"--end-zoom", L"2", L"--direction", L"in" },
        { L"--ascii", L"--start-zoom", L"2", L"--end-zoom", L"10", L"--direction", L"out" },
        { L"--ascii", L"--cols", L"5" },
        { L"--ascii", L"--cols", L"1000" },
        { L"--ascii", L"--rows", L"2" },
        { L"--ascii", L"--rows", L"500" },
        { L"--ascii", L"--width", L"5" },
        { L"--ascii", L"--height", L"2" },
        { L"--ascii", L"--char-aspect", L"0.1" },
        { L"--ascii", L"--char-aspect", L"9.0" },
        { L"--ascii", L"--charset", L"#" },
        { L"--ascii", L"--color", L"invalid" },
        { L"--ascii", L"--fps", L"0" },
        { L"--ascii", L"--fps", L"120" },
        { L"--ascii", L"--frames", L"0" },
        { L"--ascii=1" }
    };

    for (const auto& args : invalidCases)
    {
        const auto res = ParseMovieCli(args);
        ASSERT_TRUE(res.action == CliAction::Error);
        ASSERT_FALSE(res.errorMessage.empty());
    }
}

TEST_CASE(ConsoleAscii, RenderAsciiFrameDistinguishesInteriorExteriorAspectAndColors)
{
    ASSERT_EQ(64, ComputeAsciiPixelHeight(32, 2.0));
    ASSERT_EQ(32, ComputeAsciiPixelHeight(32, 1.0));
    ASSERT_TRUE(IsValidAsciiCharset(" .:-=+*#%@"));
    ASSERT_FALSE(IsValidAsciiCharset("X"));
    ASSERT_FALSE(IsValidAsciiCharset("a\nb"));

    // ANSI 256 color mapping sanity checks (cube primaries + grayscale ramp 232..255).
    ASSERT_EQ(16u, static_cast<unsigned>(RgbToAnsi256(0, 0, 0)));
    ASSERT_EQ(231u, static_cast<unsigned>(RgbToAnsi256(255, 255, 255)));
    ASSERT_EQ(196u, static_cast<unsigned>(RgbToAnsi256(255, 0, 0)));
    ASSERT_EQ(46u, static_cast<unsigned>(RgbToAnsi256(0, 255, 0)));
    ASSERT_EQ(21u, static_cast<unsigned>(RgbToAnsi256(0, 0, 255)));
    const unsigned grayIdx = static_cast<unsigned>(RgbToAnsi256(128, 128, 128));
    ASSERT_GE(grayIdx, 232u);
    ASSERT_LE(grayIdx, 255u);

    // Exact synthetic interior vs bright exterior cell mapping check.
    {
        const std::string ramp = GetAsciiCharset(AsciiCharsetPreset::Standard);
        const std::vector<float> synthIters{ -1.0f, 10.0f, -1.0f, 10.0f };
        const std::vector<uint32_t> synthPixels{ 0xFF000000u, 0xFFFFFFFFu, 0xFF000000u, 0xFFFFFFFFu };
        const std::string synthFrame = RenderAsciiFrame(synthIters, synthPixels, 2, 2, 2, 2, ramp, AsciiColorMode::None);
        const auto synthLines = SplitLines(synthFrame);
        ASSERT_EQ(2u, synthLines.size());
        ASSERT_EQ(ramp.front(), synthLines[0][0]); // Solid interior -> space (' ')
        ASSERT_EQ(ramp.back(), synthLines[0][1]);  // Bright exterior -> brightest glyph ('@')
    }

    // Render a 40x16 Mandelbrot view at 2x vertical pixel aspect (40x32 pixels).
    const int cols = 40;
    const int rows = 16;
    const int pxH = ComputeAsciiPixelHeight(rows, 2.0);
    FractalConfig cfg;
    cfg.fractalType = FractalType::Mandelbrot;
    cfg.SetCenter(-0.75, 0.0);
    cfg.zoom = 1.0;
    cfg.width = cols;
    cfg.height = pxH;
    cfg.maxIterations = 200;

    FractalEngine engine(ExecutionMode::Automatic);
    std::vector<float> iters;
    engine.Compute(cfg, iters);

    PaletteSettings pal{};
    pal.theme.SetPreset(PresetTheme::ElectricBlue);
    std::vector<uint32_t> pixels(iters.size());
    pal.theme.Recolor(iters, pixels.data(), pixels.size(), pal, RecolorContext{ cfg.fractalType, cfg.width });

    const std::string ramp = GetAsciiCharset(AsciiCharsetPreset::Standard);
    const std::string mono = RenderAsciiFrame(iters, pixels, cols, pxH, cols, rows, ramp, AsciiColorMode::None);
    ASSERT_TRUE(mono.find('\x1b') == std::string::npos);

    const auto monoLines = SplitLines(mono);
    ASSERT_EQ(static_cast<size_t>(rows), monoLines.size());
    int spaceCount = 0;
    int nonSpaceCount = 0;
    for (const auto& line : monoLines)
    {
        ASSERT_EQ(static_cast<size_t>(cols), line.size());
        for (char c : line)
        {
            ASSERT_TRUE(static_cast<unsigned char>(c) >= 0x20u && static_cast<unsigned char>(c) <= 0x7Eu);
            if (c == ' ') ++spaceCount;
            else ++nonSpaceCount;
        }
    }
    ASSERT_GT(spaceCount, 20);
    ASSERT_GT(nonSpaceCount, 100);

    // TrueColor mode emits 24-bit ANSI sequences and strips cleanly back to the exact monochrome ASCII frame.
    const std::string tc = RenderAsciiFrame(iters, pixels, cols, pxH, cols, rows, ramp, AsciiColorMode::TrueColor);
    ASSERT_TRUE(tc.find("\x1b[38;2;") != std::string::npos);
    ASSERT_TRUE(tc.find("\x1b[0m") != std::string::npos);
    ASSERT_TRUE(StripAnsiEscapes(tc) == mono);

    // 256-color mode emits 8-bit ANSI sequences and strips cleanly back to the exact monochrome ASCII frame.
    const std::string c256 = RenderAsciiFrame(iters, pixels, cols, pxH, cols, rows, ramp, AsciiColorMode::Ansi256);
    ASSERT_TRUE(c256.find("\x1b[38;5;") != std::string::npos);
    ASSERT_TRUE(c256.find("\x1b[0m") != std::string::npos);
    ASSERT_TRUE(StripAnsiEscapes(c256) == mono);
}

TEST_CASE(ConsoleAscii, AutoZoomAndSeededAutoTargetAdvanceDeterministically)
{
    ConsoleAsciiOptions opts;
    opts.start.fractalType = FractalType::Mandelbrot;
    opts.start.SetCenter(-0.75, 0.0);
    opts.start.zoom = 1.0;
    opts.autoZoom = true;
    opts.zoomIn = true;
    opts.zoomSpeed = 2.0;
    opts.autoTarget = true;
    opts.targetSeed = 424242ULL;
    opts.autoScaleIterations = true;
    opts.baseIterations = 300;
    opts.useGpu = false;
    opts.fps = 15;

    ConsoleAsciiSession sessionA(opts, 48, 18);
    ConsoleAsciiSession sessionB(opts, 48, 18);

    std::string lastFrameA;
    std::string lastFrameB;
    double prevZoom = sessionA.Config().zoom;
    for (int i = 0; i < 12; ++i)
    {
        lastFrameA = sessionA.RenderFrame(static_cast<double>(i) / 15.0, 15.0, AsciiColorMode::None);
        lastFrameB = sessionB.RenderFrame(static_cast<double>(i) / 15.0, 15.0, AsciiColorMode::None);
        ASSERT_TRUE(lastFrameA == lastFrameB);
        ASSERT_TRUE(sessionA.StepAutoZoom(0.15));
        ASSERT_TRUE(sessionB.StepAutoZoom(0.15));
        ASSERT_GT(sessionA.Config().zoom, prevZoom);
        prevZoom = sessionA.Config().zoom;
    }

    // Verify zoom advanced significantly, iterations scaled up, and auto-target moved away from default center.
    ASSERT_GT(sessionA.Config().zoom, 10.0);
    ASSERT_GT(sessionA.Config().maxIterations, 300);
    ASSERT_NEAR(sessionA.TargetX().ToDouble(), sessionB.TargetX().ToDouble(), 1e-15);
    ASSERT_NEAR(sessionA.TargetY().ToDouble(), sessionB.TargetY().ToDouble(), 1e-15);
    const double movedDist = std::hypot(
        sessionA.TargetX().ToDouble() - (-0.75),
        sessionA.TargetY().ToDouble() - 0.0);
    ASSERT_GT(movedDist, 1e-4);

    // Explicit --end-zoom stops cleanly on arrival.
    ConsoleAsciiOptions bounded;
    bounded.start.SetCenter(-0.7436438870371587, 0.1318259042053119);
    bounded.start.zoom = 1.0;
    bounded.targetX = bounded.start.hpCenterX;
    bounded.targetY = bounded.start.hpCenterY;
    bounded.autoZoom = true;
    bounded.zoomIn = true;
    bounded.zoomSpeed = 4.0;
    bounded.endZoom = 8.0;
    bounded.useGpu = false;

    ConsoleAsciiSession boundedSession(bounded, 40, 14);
    int steps = 0;
    while (boundedSession.IsZooming() && steps < 50)
    {
        boundedSession.StepAutoZoom(0.1);
        ++steps;
    }
    ASSERT_FALSE(boundedSession.IsZooming());
    ASSERT_TRUE(boundedSession.ReachedZoomBound());
    ASSERT_NEAR(8.0, boundedSession.Config().zoom, 1e-9);
}

TEST_CASE(ConsoleAscii, InteractiveKeyActionsNavigateAndToggleLiveState)
{
    ConsoleAsciiOptions opts;
    opts.start.SetCenter(-0.75, 0.0);
    opts.start.zoom = 2.0;
    opts.targetX = opts.start.hpCenterX;
    opts.targetY = opts.start.hpCenterY;
    opts.autoZoom = false;
    opts.useGpu = false;

    ConsoleAsciiSession session(opts, 40, 14);
    ASSERT_FALSE(session.RenderFrame(0.0, 0.0, AsciiColorMode::None).empty());

    // Play / pause auto-zoom.
    ASSERT_FALSE(session.IsZooming());
    ASSERT_TRUE(session.ApplyKeyAction(ConsoleKeyAction::ToggleAutoZoom));
    ASSERT_TRUE(session.IsZooming());
    ASSERT_TRUE(session.ApplyKeyAction(ConsoleKeyAction::ToggleAutoZoom));
    ASSERT_FALSE(session.IsZooming());

    // Toggle auto-target & direction.
    ASSERT_TRUE(session.ApplyKeyAction(ConsoleKeyAction::ToggleAutoTarget));
    ASSERT_TRUE(session.IsAutoTarget());
    ASSERT_TRUE(session.ApplyKeyAction(ConsoleKeyAction::ToggleDirection));
    ASSERT_FALSE(session.IsZoomIn());

    // Speed adjustments.
    const double initialSpeed = session.ZoomSpeed();
    ASSERT_TRUE(session.ApplyKeyAction(ConsoleKeyAction::SpeedUp));
    ASSERT_GT(session.ZoomSpeed(), initialSpeed);
    ASSERT_TRUE(session.ApplyKeyAction(ConsoleKeyAction::SpeedDown));
    ASSERT_NEAR(initialSpeed, session.ZoomSpeed(), 1e-12);

    // Step zoom & pan (M7: center zoom must have zero half-pixel drift).
    const double beforeZoom = session.Config().zoom;
    const double zoomCenterX = session.Config().CenterX();
    const double zoomCenterY = session.Config().CenterY();
    ASSERT_TRUE(session.ApplyKeyAction(ConsoleKeyAction::ZoomInStep));
    ASSERT_NEAR(beforeZoom * 2.0, session.Config().zoom, 1e-9);
    ASSERT_NEAR(zoomCenterX, session.Config().CenterX(), 1e-15);
    ASSERT_NEAR(zoomCenterY, session.Config().CenterY(), 1e-15);
    ASSERT_TRUE(session.ApplyKeyAction(ConsoleKeyAction::ZoomOutStep));
    ASSERT_NEAR(beforeZoom, session.Config().zoom, 1e-9);
    ASSERT_NEAR(zoomCenterX, session.Config().CenterX(), 1e-15);
    ASSERT_NEAR(zoomCenterY, session.Config().CenterY(), 1e-15);

    const double beforeX = session.Config().CenterX();
    const double beforeY = session.Config().CenterY();
    ASSERT_TRUE(session.ApplyKeyAction(ConsoleKeyAction::PanRight));
    ASSERT_GT(session.Config().CenterX(), beforeX);
    ASSERT_TRUE(session.ApplyKeyAction(ConsoleKeyAction::PanLeft));
    ASSERT_NEAR(beforeX, session.Config().CenterX(), 1e-12);
    ASSERT_TRUE(session.ApplyKeyAction(ConsoleKeyAction::PanUp));
    ASSERT_GT(session.Config().CenterY(), beforeY);
    ASSERT_TRUE(session.ApplyKeyAction(ConsoleKeyAction::PanDown));
    ASSERT_NEAR(beforeY, session.Config().CenterY(), 1e-12);

    // Resize updates session grid dimensions and invalidates stale layout.
    session.Resize(60, 20);
    ASSERT_EQ(60, session.Cols());
    ASSERT_EQ(20, session.Rows());

    // Cycle fractal, theme, color mode, charset, HUD, reset, quit.
    const FractalType initialFractal = session.Config().fractalType;
    ASSERT_TRUE(session.ApplyKeyAction(ConsoleKeyAction::NextFractal));
    ASSERT_TRUE(session.Config().fractalType != initialFractal);

    const PresetTheme initialTheme = session.Theme().CurrentPreset();
    ASSERT_TRUE(session.ApplyKeyAction(ConsoleKeyAction::NextTheme));
    ASSERT_TRUE(session.Theme().CurrentPreset() != initialTheme);

    const AsciiColorMode initialColorMode = session.PreferredColorMode();
    ASSERT_TRUE(session.ApplyKeyAction(ConsoleKeyAction::CycleColorMode));
    ASSERT_TRUE(session.PreferredColorMode() != initialColorMode);

    const std::string initialCharset(session.ActiveCharset());
    ASSERT_TRUE(session.ApplyKeyAction(ConsoleKeyAction::CycleCharset));
    ASSERT_TRUE(std::string(session.ActiveCharset()) != initialCharset);

    ASSERT_TRUE(session.ShowHud());
    ASSERT_TRUE(session.ApplyKeyAction(ConsoleKeyAction::ToggleHud));
    ASSERT_FALSE(session.ShowHud());

    ASSERT_TRUE(session.ApplyKeyAction(ConsoleKeyAction::ResetView));
    ASSERT_TRUE(session.Config().fractalType == FractalType::Mandelbrot);
    ASSERT_NEAR(-0.75, session.Config().CenterX(), 1e-12);
    ASSERT_NEAR(2.0, session.Config().zoom, 1e-12);

    ASSERT_FALSE(session.ApplyKeyAction(ConsoleKeyAction::Quit));
}

TEST_CASE(ConsoleAscii, EndToEndRunConsoleAsciiCliSnapshotsLiveZoomAndCancel)
{
    // 1. Single static ASCII snapshot.
    const auto snapParsed = ParseMovieCli({
        L"--ascii",
        L"--once",
        L"--cols", L"50",
        L"--rows", L"16",
        L"--no-color",
        L"--cpu"
    });
    ASSERT_TRUE(snapParsed.action == CliAction::ConsoleAscii);

    std::ostringstream snapOut;
    std::wostringstream snapErr;
    ASSERT_EQ(0, RunConsoleAsciiCli(snapParsed.consoleOptions, snapOut, snapErr, nullptr, false));
    ASSERT_TRUE(snapErr.str().empty());
    const auto snapLines = SplitLines(snapOut.str());
    // 16 fractal lines + 1 HUD summary line.
    ASSERT_EQ(17u, snapLines.size());
    ASSERT_EQ(50u, snapLines[0].size());
    ASSERT_TRUE(snapLines[16].find("Mandelbrot") != std::string::npos);
    ASSERT_TRUE(snapLines[16].find("Zoom: 1.00x") != std::string::npos);

    // 2. Multi-frame non-interactive auto-zoom with auto-target.
    const auto zoomParsed = ParseMovieCli({
        L"--ascii",
        L"--auto-zoom",
        L"--auto-target",
        L"--seed", L"77",
        L"--cols", L"72",
        L"--rows", L"12",
        L"--frames", L"4",
        L"--fps", L"10",
        L"--zoom-speed", L"3.0",
        L"--no-color",
        L"--cpu"
    });
    ASSERT_TRUE(zoomParsed.action == CliAction::ConsoleAscii);

    std::ostringstream zoomOut;
    std::wostringstream zoomErr;
    ASSERT_EQ(0, RunConsoleAsciiCli(zoomParsed.consoleOptions, zoomOut, zoomErr, nullptr, false));
    ASSERT_TRUE(zoomErr.str().empty());
    const std::string zoomText = zoomOut.str();
    ASSERT_TRUE(zoomText.find("AUTO-ZOOM IN") != std::string::npos);
    ASSERT_TRUE(zoomText.find("AUTO-TARGET") != std::string::npos);
    std::vector<double> reportedZooms;
    size_t zPos = 0;
    while ((zPos = zoomText.find("Zoom: ", zPos)) != std::string::npos)
    {
        zPos += 6;
        char* endPtr = nullptr;
        const double zVal = std::strtod(zoomText.c_str() + zPos, &endPtr);
        if (endPtr != zoomText.c_str() + zPos && std::isfinite(zVal))
        {
            reportedZooms.push_back(zVal);
        }
    }
    ASSERT_EQ(static_cast<size_t>(4), reportedZooms.size());
    ASSERT_NEAR(1.0, reportedZooms.front(), 0.05);
    for (size_t i = 1; i < reportedZooms.size(); ++i)
    {
        ASSERT_GT(reportedZooms[i], reportedZooms[i - 1]);
    }
    ASSERT_GT(reportedZooms.back(), 1.2);

    // 3. Interactive terminal mode emits cursor-home, TrueColor ANSI, and controls HUD.
    const auto ttyParsed = ParseMovieCli({
        L"--ascii",
        L"--auto-zoom",
        L"--cols", L"44",
        L"--rows", L"14",
        L"--frames", L"2",
        L"--fps", L"60",
        L"--color", L"truecolor",
        L"--cpu"
    });
    ASSERT_TRUE(ttyParsed.action == CliAction::ConsoleAscii);
    std::ostringstream ttyOut;
    std::wostringstream ttyErr;
    ASSERT_EQ(0, RunConsoleAsciiCli(ttyParsed.consoleOptions, ttyOut, ttyErr, nullptr, true));
    ASSERT_TRUE(ttyErr.str().empty());
    const std::string ttyText = ttyOut.str();
    ASSERT_TRUE(ttyText.find("\x1b[H") != std::string::npos);
    ASSERT_TRUE(ttyText.find("\x1b[38;2;") != std::string::npos);
    ASSERT_TRUE(ttyText.find("[Space] Zoom") != std::string::npos);

    // 4. Quiet mode suppresses HUD chrome.
    const auto quietParsed = ParseMovieCli({
        L"--ascii",
        L"--once",
        L"--cols", L"30",
        L"--rows", L"10",
        L"--no-color",
        L"--quiet",
        L"--cpu"
    });
    std::ostringstream quietOut;
    std::wostringstream quietErr;
    ASSERT_EQ(0, RunConsoleAsciiCli(quietParsed.consoleOptions, quietOut, quietErr, nullptr, false));
    ASSERT_EQ(10u, SplitLines(quietOut.str()).size());

    // 5. External cancellation exits cleanly with code 130.
    std::atomic<bool> cancel{ true };
    std::ostringstream cancelOut;
    std::wostringstream cancelErr;
    ASSERT_EQ(130, RunConsoleAsciiCli(zoomParsed.consoleOptions, cancelOut, cancelErr, &cancel, false));
}

TEST_CASE(ConsoleAscii, StabilizationEliminatesBoundaryChatterAndPreservesMonotonicRamp)
{
    const std::string ramp = GetAsciiCharset(AsciiCharsetPreset::Standard); // 10 chars, indices 0..9
    const int cols = 8;
    const int rows = 4;
    FractalConfig cfg;
    cfg.width = cols;
    cfg.height = rows;
    cfg.SetCenter(-0.75, 0.0);
    cfg.zoom = 2.0;

    auto makeGrayFrame = [&](uint8_t v)
    {
        const size_t n = static_cast<size_t>(cols) * static_cast<size_t>(rows);
        std::vector<float> iters(n, 10.0f); // exterior
        const uint32_t bgra = 0xFF000000u | (static_cast<uint32_t>(v) << 16) | (static_cast<uint32_t>(v) << 8) | v;
        std::vector<uint32_t> pixels(n, bgra);
        return std::make_pair(std::move(iters), std::move(pixels));
    };

    // Oscillate luminance tightly across the boundary between ramp index 4 ('+') and 5 ('*').
    // With minExteriorIdx=1 and maxRampIdx=9, rampPos = 1 + (v/255)*8.
    // v=108 -> rampPos ~ 4.39 (raw rounds to 4), v=116 -> rampPos ~ 4.64 (raw rounds to 5).
    AsciiTemporalState state;
    char firstStableChar = '\0';
    int stableFlips = 0;
    int rawFlips = 0;
    char prevRawChar = '\0';
    char prevStableChar = '\0';

    for (int f = 0; f < 10; ++f)
    {
        const uint8_t v = (f % 2 == 0) ? 108u : 116u;
        const auto [iters, pixels] = makeGrayFrame(v);

        const std::string raw = RenderAsciiFrame(iters, pixels, cols, rows, cols, rows, ramp, AsciiColorMode::None);
        const std::string stable = RenderAsciiFrameStabilized(iters, pixels, cfg, cols, rows, ramp, AsciiColorMode::None, &state);
        ASSERT_FALSE(raw.empty());
        ASSERT_FALSE(stable.empty());

        const char rc = raw[0];
        const char sc = stable[0];
        if (f == 0)
        {
            firstStableChar = sc;
        }
        else
        {
            if (rc != prevRawChar) ++rawFlips;
            if (sc != prevStableChar) ++stableFlips;
        }
        prevRawChar = rc;
        prevStableChar = sc;
    }

    ASSERT_EQ(9, rawFlips);
    ASSERT_EQ(0, stableFlips);
    ASSERT_TRUE(prevStableChar == firstStableChar);

    // Monotonic sweep from dark to bright must traverse the ramp strictly upward without getting stuck or regressing.
    AsciiTemporalState sweepState;
    std::string visited;
    for (int step = 0; step <= 255; step += 15)
    {
        const auto [iters, pixels] = makeGrayFrame(static_cast<uint8_t>(step));
        const std::string frame = RenderAsciiFrameStabilized(iters, pixels, cfg, cols, rows, ramp, AsciiColorMode::None, &sweepState);
        const char ch = frame[0];
        if (visited.empty() || visited.back() != ch)
        {
            visited.push_back(ch);
        }
    }
    ASSERT_GE(visited.size(), 6u);
    ASSERT_EQ(ramp.back(), visited.back());
    for (size_t i = 1; i < visited.size(); ++i)
    {
        const size_t prevIdx = ramp.find(visited[i - 1]);
        const size_t currIdx = ramp.find(visited[i]);
        ASSERT_TRUE(prevIdx != std::string::npos && currIdx != std::string::npos);
        ASSERT_GT(currIdx, prevIdx);
    }
}

TEST_CASE(ConsoleAscii, ZoomAnimationStabilityReducesCharacterJitter)
{
    const int cols = 64;
    const int rows = 20;
    const std::string ramp = GetAsciiCharset(AsciiCharsetPreset::Standard);

    // Zoom into Seahorse Valley (high-detail spiral filaments where naive point-sampling flickers heavily).
    ConsoleAsciiOptions opts;
    opts.start.fractalType = FractalType::Mandelbrot;
    opts.start.SetCenter(-0.7436438870371587, 0.1318259042053119);
    opts.start.zoom = 12.0;
    opts.targetX = opts.start.hpCenterX;
    opts.targetY = opts.start.hpCenterY;
    opts.autoZoom = true;
    opts.zoomIn = true;
    opts.zoomSpeed = 1.0;
    opts.autoScaleIterations = true;
    opts.baseIterations = 400;
    opts.useGpu = false;
    opts.fps = 15;

    ConsoleAsciiSession stabilizedSession(opts, cols, rows);

    // Compare against naive un-supersampled, un-stabilized rendering along the exact same camera trajectory.
    FractalEngine rawEngine(ExecutionMode::Automatic);
    const int rawPxH = ComputeAsciiPixelHeight(rows, opts.charAspect);

    std::vector<std::string> stableFrames;
    std::vector<std::string> rawFrames;
    constexpr int kFrameCount = 24;
    stableFrames.reserve(kFrameCount);
    rawFrames.reserve(kFrameCount);

    for (int f = 0; f < kFrameCount; ++f)
    {
        // Render naive baseline at the exact same camera coordinates & zoom.
        FractalConfig rawCfg = stabilizedSession.Config();
        rawCfg.width = cols;
        rawCfg.height = rawPxH;
        std::vector<float> rawIters;
        rawEngine.Compute(rawCfg, rawIters, nullptr, nullptr);
        std::vector<uint32_t> rawPixels(rawIters.size());
        opts.palette.theme.Recolor(rawIters, rawPixels.data(), rawPixels.size(),
            opts.palette, RecolorContext{ rawCfg.fractalType, rawCfg.width, nullptr, true });
        rawFrames.push_back(RenderAsciiFrame(rawIters, rawPixels, cols, rawPxH, cols, rows, ramp, AsciiColorMode::None));

        // Render stabilized session frame.
        stableFrames.push_back(stabilizedSession.RenderFrame(static_cast<double>(f) / 15.0, 15.0, AsciiColorMode::None));
        stabilizedSession.StepAutoZoom(1.0 / 15.0);
    }

    auto measureJitter = [](const std::vector<std::string>& frames, int& outFlips, int& outBounceBacks)
    {
        outFlips = 0;
        outBounceBacks = 0;
        for (size_t f = 1; f < frames.size(); ++f)
        {
            const size_t len = std::min(frames[f].size(), frames[f - 1].size());
            for (size_t i = 0; i < len; ++i)
            {
                if (frames[f][i] == '\n') continue;
                if (frames[f][i] != frames[f - 1][i])
                {
                    ++outFlips;
                    if (f >= 2 && frames[f][i] == frames[f - 2][i])
                    {
                        ++outBounceBacks;
                    }
                }
            }
        }
    };

    int rawFlips = 0, rawBounces = 0;
    int stableFlips = 0, stableBounces = 0;
    measureJitter(rawFrames, rawFlips, rawBounces);
    measureJitter(stableFrames, stableFlips, stableBounces);

    // Stabilized rendering should dramatically cut both total character churn and A->B->A bounce-back flicker.
    ASSERT_GT(rawFlips, 0);
    ASSERT_GT(rawBounces, 0);
    ASSERT_LT(stableFlips, rawFlips);
    ASSERT_LT(stableBounces * 2, rawBounces);

    // Confirm stabilized output still preserves rich contrast across multiple ASCII levels.
    bool sawDark = false;
    bool sawBright = false;
    for (char c : stableFrames.back())
    {
        if (c == ' ' || c == '.' || c == ':') sawDark = true;
        if (c == '#' || c == '%' || c == '@') sawBright = true;
    }
    ASSERT_TRUE(sawDark);
    ASSERT_TRUE(sawBright);
}

TEST_CASE(ConsoleAscii, InteractiveSingleSnapshotPreservesColorAndReprojectedHysteresis)
{
    // 1. --once on an interactive terminal must keep TrueColor for --color auto without alt-screen.
    {
        const auto parsed = ParseMovieCli({
            L"--ascii", L"--once", L"--cols", L"32", L"--rows", L"10",
            L"--color", L"auto", L"--cpu"
        });
        ASSERT_TRUE(parsed.action == CliAction::ConsoleAscii);
        std::ostringstream out;
        std::wostringstream err;
        ASSERT_EQ(0, RunConsoleAsciiCli(parsed.consoleOptions, out, err, nullptr, true));
        ASSERT_TRUE(err.str().empty());
        const std::string text = out.str();
        ASSERT_TRUE(text.find("\x1b[38;2;") != std::string::npos);
        ASSERT_TRUE(text.find("\x1b[?1049h") == std::string::npos);
        ASSERT_TRUE(text.find("\x1b[H") == std::string::npos);
        ASSERT_TRUE(text.find("[Space] Zoom") == std::string::npos);
    }

    // 2. --frames 1 with explicit --color 256 on an interactive terminal must emit 256-color ANSI.
    {
        const auto parsed = ParseMovieCli({
            L"--ascii", L"--frames", L"1", L"--cols", L"32", L"--rows", L"10",
            L"--color", L"256", L"--cpu"
        });
        ASSERT_TRUE(parsed.action == CliAction::ConsoleAscii);
        std::ostringstream out;
        std::wostringstream err;
        ASSERT_EQ(0, RunConsoleAsciiCli(parsed.consoleOptions, out, err, nullptr, true));
        ASSERT_TRUE(err.str().empty());
        const std::string text = out.str();
        ASSERT_TRUE(text.find("\x1b[38;5;") != std::string::npos);
        ASSERT_TRUE(text.find("\x1b[?1049h") == std::string::npos);
        ASSERT_TRUE(text.find("\x1b[H") == std::string::npos);
        ASSERT_TRUE(text.find("[Space] Zoom") == std::string::npos);
    }

    // 3. Reprojected glyph hysteresis must read the motion-compensated previous cell, not static cellIdx.
    //    Use a two-tone Frame 1 (dark left half, mid-gray right half) and pan right by 2 cells so:
    //    - interior column 3 reprojects from prevCx=5 (ramp[5]) while static cellIdx=3 was dark (ramp[2]),
    //    - newly revealed border column 7 has prevCx=9 (out-of-bounds) while static cellIdx=7 was ramp[5].
    {
        const std::string ramp = GetAsciiCharset(AsciiCharsetPreset::Standard); // 10 chars, indices 0..9
        const int cols = 8;
        const int rows = 4;
        const size_t n = static_cast<size_t>(cols) * static_cast<size_t>(rows);

        FractalConfig cfg1;
        cfg1.width = cols;
        cfg1.height = rows;
        cfg1.SetCenter(0.0, 0.0);
        cfg1.zoom = 1.0; // spanX = 3.0 -> 1 cell = 0.375

        // Frame 1: left half (cx < 4) dark (0x20 -> ramp[2]), right half (cx >= 4) mid-gray (0x80 -> ramp[5]).
        const std::vector<float> iters(n, 10.0f);
        const uint32_t bgraDark = 0xFF202020u;
        const uint32_t bgraMid = 0xFF808080u;
        std::vector<uint32_t> pixels1(n, bgraMid);
        for (int ry = 0; ry < rows; ++ry)
        {
            for (int cx = 0; cx < cols / 2; ++cx)
            {
                pixels1[static_cast<size_t>(ry) * static_cast<size_t>(cols) + static_cast<size_t>(cx)] = bgraDark;
            }
        }
        AsciiTemporalState state;
        const std::string frame1 = RenderAsciiFrameStabilized(iters, pixels1, cfg1, cols, rows, ramp, AsciiColorMode::None, &state);
        ASSERT_FALSE(frame1.empty());
        ASSERT_EQ(ramp[2], frame1[3]);
        ASSERT_EQ(ramp[5], frame1[5]);
        ASSERT_EQ(ramp[5], frame1[cols - 1]);

        // Frame 2: pan right by 2 cells (+0.75) with uniform v = 148 -> rampPos ~ 5.64 (within 0.5 + 0.34 = 0.84
        // of ramp[5], outside hysteresis range of ramp[2]).
        // - Column 0 (prevCx=2 was ramp[2]): no hysteresis -> ramp[6].
        // - Column 3 (static was ramp[2], reprojected prevCx=5 was ramp[5]): in-bounds reprojection holds ramp[5].
        // - Column 7 (static was ramp[5], reprojected prevCx=9 is OOB): skipping OOB hysteresis selects ramp[6].
        FractalConfig cfg2 = cfg1;
        cfg2.SetCenter(0.75, 0.0);
        const uint32_t bgraCurr = 0xFF949494u; // 148
        const std::vector<uint32_t> pixels2(n, bgraCurr);
        const std::string frame2 = RenderAsciiFrameStabilized(iters, pixels2, cfg2, cols, rows, ramp, AsciiColorMode::None, &state);
        ASSERT_FALSE(frame2.empty());
        ASSERT_EQ(ramp[6], frame2[0]);
        ASSERT_EQ(ramp[5], frame2[3]);
        ASSERT_EQ(ramp[6], frame2[cols - 1]);
    }
}

TEST_CASE(ConsoleAscii, Phase2ACliValidationAndOptionsValidate)
{
    const std::vector<std::vector<std::wstring>> invalidCases{
        { L"--ascii", L"--cols", L"80", L"--width", L"80" },
        { L"--ascii", L"--rows", L"24", L"--height", L"24" },
        { L"--ascii", L"--once", L"--end-zoom", L"100" },
        { L"--ascii", L"--once", L"--auto-target" },
        { L"--ascii", L"--once", L"--zoom-speed", L"2.0" },
        { L"--ascii", L"--once", L"--direction", L"out" },
        { L"--ascii", L"--once", L"--target-x", L"0.0" },
        { L"--ascii", L"--frames", L"1", L"--auto-zoom" },
        { L"--ascii", L"--auto-target", L"--start-zoom", L"10", L"--end-zoom", L"10" }
    };
    for (const auto& args : invalidCases)
    {
        const auto parsed = ParseMovieCli(args);
        ASSERT_TRUE(parsed.action == CliAction::Error);
    }

    // Programmatic ConsoleAsciiOptions::Validate() checks.
    ConsoleAsciiOptions opts;
    opts.Validate();

    {
        ConsoleAsciiOptions bad = opts;
        bad.cols = 3;
        bool threw = false;
        try { bad.Validate(); }
        catch (const std::invalid_argument&) { threw = true; }
        ASSERT_TRUE(threw);
    }
    {
        ConsoleAsciiOptions bad = opts;
        bad.once = true;
        bad.autoZoom = true;
        ASSERT_THROWS(bad.Validate(), std::invalid_argument);
    }
}

TEST_CASE(ConsoleAscii, M13_ColoringModeInvalidatesTemporalHistoryAndLargeCharsetNoTruncation)
{
    // 1. ColoringMode change must invalidate temporal reprojection instead of blending old history.
    //    Use a non-uniform checkerboard Frame 2 so 3x3 neighborhood clamping spans [dark, bright],
    //    and include a same-mode negative control proving history WOULD blend if not invalidated.
    {
        const std::string ramp = GetAsciiCharset(AsciiCharsetPreset::Standard);
        const int cols = 8;
        const int rows = 4;
        const size_t n = static_cast<size_t>(cols) * static_cast<size_t>(rows);
        const std::vector<float> iters(n, 10.0f);

        FractalConfig cfgA;
        cfgA.width = cols;
        cfgA.height = rows;
        cfgA.SetCenter(-0.75, 0.0);
        cfgA.zoom = 2.0;
        cfgA.coloringMode = ColoringMode::EscapeTime;

        const std::vector<uint32_t> darkPixels(n, 0xFF202020u);
        std::vector<uint32_t> checkerPixels(n, 0xFF202020u);
        for (int ry = 0; ry < rows; ++ry)
        {
            for (int cx = 0; cx < cols; ++cx)
            {
                if (((ry + cx) & 1) == 0)
                {
                    checkerPixels[static_cast<size_t>(ry) * static_cast<size_t>(cols) + static_cast<size_t>(cx)] = 0xFFF0F0F0u;
                }
            }
        }
        const std::string fresh = RenderAsciiFrame(iters, checkerPixels, cols, rows, cols, rows, ramp, AsciiColorMode::None);

        // Negative control: keeping the SAME coloringMode blends dark history into bright checker cells.
        AsciiTemporalState sameModeState;
        (void)RenderAsciiFrameStabilized(iters, darkPixels, cfgA, cols, rows, ramp, AsciiColorMode::None, &sameModeState);
        ASSERT_TRUE(sameModeState.valid);
        const std::string blended = RenderAsciiFrameStabilized(iters, checkerPixels, cfgA, cols, rows, ramp, AsciiColorMode::None, &sameModeState);
        ASSERT_FALSE(blended == fresh);

        // Positive check: switching coloringMode invalidates history and matches fresh render identically.
        AsciiTemporalState switchState;
        (void)RenderAsciiFrameStabilized(iters, darkPixels, cfgA, cols, rows, ramp, AsciiColorMode::None, &switchState);
        ASSERT_TRUE(switchState.valid);
        FractalConfig cfgB = cfgA;
        cfgB.coloringMode = ColoringMode::StripeAverage;
        const std::string switched = RenderAsciiFrameStabilized(iters, checkerPixels, cfgB, cols, rows, ramp, AsciiColorMode::None, &switchState);
        ASSERT_TRUE(switched == fresh);
    }

    // 2. Custom charset longer than 256 characters must preserve rampIdx > 255 without uint8_t wraparound.
    {
        std::string largeRamp(300, '.');
        largeRamp[0] = ' ';
        largeRamp[299] = '#';
        ASSERT_TRUE(IsValidAsciiCharset(largeRamp));

        const int cols = 4;
        const int rows = 2;
        const size_t n = static_cast<size_t>(cols) * static_cast<size_t>(rows);
        FractalConfig cfg;
        cfg.width = cols;
        cfg.height = rows;
        cfg.SetCenter(-0.75, 0.0);
        cfg.zoom = 2.0;

        const std::vector<float> iters(n, 12.0f);
        const std::vector<uint32_t> whitePixels(n, 0xFFFFFFFFu);

        AsciiTemporalState state;
        const std::string f1 = RenderAsciiFrameStabilized(iters, whitePixels, cfg, cols, rows, largeRamp, AsciiColorMode::None, &state);
        ASSERT_EQ('#', f1[0]);
        ASSERT_EQ(299u, static_cast<unsigned>(state.cells[0].rampIdx));

        // Second frame with identical input must still keep index 299 ('#') under hysteresis (no 299->43 wrap).
        const std::string f2 = RenderAsciiFrameStabilized(iters, whitePixels, cfg, cols, rows, largeRamp, AsciiColorMode::None, &state);
        ASSERT_EQ('#', f2[0]);
        ASSERT_EQ(299u, static_cast<unsigned>(state.cells[0].rampIdx));
    }
}

TEST_CASE(ConsoleAscii, M13_MixedAxisResamplingAndClearToEndOfScreen)
{
    const std::string ramp = GetAsciiCharset(AsciiCharsetPreset::Standard);

    // 1. Mixed upsample X (pixelWidth=4 < cols=20) + downsample Y (pixelHeight=32 > rows=10):
    //    every single cell must sample at least one bright exterior pixel (zero blank gaps).
    {
        const int pw = 4, ph = 32, cols = 20, rows = 10;
        const size_t n = static_cast<size_t>(pw) * static_cast<size_t>(ph);
        const std::vector<float> iters(n, 15.0f);
        const std::vector<uint32_t> white(n, 0xFFFFFFFFu);
        const std::string frame = RenderAsciiFrame(iters, white, pw, ph, cols, rows, ramp, AsciiColorMode::None);
        const auto lines = SplitLines(frame);
        ASSERT_EQ(static_cast<size_t>(rows), lines.size());
        for (const auto& line : lines)
        {
            ASSERT_EQ(static_cast<size_t>(cols), line.size());
            for (char c : line)
            {
                ASSERT_EQ(ramp.back(), c);
            }
        }
    }

    // 2. Mixed downsample X (pixelWidth=40 > cols=12) + upsample Y (pixelHeight=3 < rows=15):
    //    every single cell must also be non-blank.
    {
        const int pw = 40, ph = 3, cols = 12, rows = 15;
        const size_t n = static_cast<size_t>(pw) * static_cast<size_t>(ph);
        const std::vector<float> iters(n, 15.0f);
        const std::vector<uint32_t> white(n, 0xFFFFFFFFu);
        const std::string frame = RenderAsciiFrame(iters, white, pw, ph, cols, rows, ramp, AsciiColorMode::None);
        const auto lines = SplitLines(frame);
        ASSERT_EQ(static_cast<size_t>(rows), lines.size());
        for (const auto& line : lines)
        {
            ASSERT_EQ(static_cast<size_t>(cols), line.size());
            for (char c : line)
            {
                ASSERT_EQ(ramp.back(), c);
            }
        }
    }

    // 3. Interactive redraw must emit clear-to-end-of-screen (\x1b[J) to prevent stale bottom rows.
    {
        const auto parsed = ParseMovieCli({
            L"--ascii", L"--auto-zoom", L"--cols", L"32", L"--rows", L"10",
            L"--frames", L"2", L"--fps", L"60", L"--cpu"
        });
        ASSERT_TRUE(parsed.action == CliAction::ConsoleAscii);
        std::ostringstream out;
        std::wostringstream err;
        ASSERT_EQ(0, RunConsoleAsciiCli(parsed.consoleOptions, out, err, nullptr, true));
        ASSERT_TRUE(err.str().empty());
        ASSERT_TRUE(out.str().find("\x1b[J") != std::string::npos);
    }
}

TEST_CASE(ConsoleAscii, M13_EscapeParserAndSessionResetView)
{
    // 1. Escape parser decodes CSI arrows, modified CSI arrows, SS3 arrows, split sequences, and multi-key bursts.
    {
        detail::ConsoleEscapeParser parser;

        // SS3 arrows (\x1bOA..D) must map to pan actions, never Quit.
        parser.Feed("\x1bOA\x1bOB\x1bOC\x1bOD");
        ASSERT_TRUE(parser.NextAction(false) == ConsoleKeyAction::PanUp);
        ASSERT_TRUE(parser.NextAction(false) == ConsoleKeyAction::PanDown);
        ASSERT_TRUE(parser.NextAction(false) == ConsoleKeyAction::PanRight);
        ASSERT_TRUE(parser.NextAction(false) == ConsoleKeyAction::PanLeft);
        ASSERT_TRUE(parser.NextAction(true) == ConsoleKeyAction::None);

        // Split multi-byte SS3 arrival: \x1b, then O, then C.
        parser.Feed("\x1b");
        ASSERT_TRUE(parser.HasPendingEscape());
        ASSERT_TRUE(parser.NextAction(false) == ConsoleKeyAction::None);
        parser.Feed("O");
        ASSERT_TRUE(parser.HasPendingEscape());
        ASSERT_TRUE(parser.NextAction(false) == ConsoleKeyAction::None);
        parser.Feed("C");
        ASSERT_FALSE(parser.HasPendingEscape());
        ASSERT_TRUE(parser.NextAction(false) == ConsoleKeyAction::PanRight);

        // Parameterized CSI arrow + multi-key ASCII burst in one read.
        parser.Feed("\x1b[1;5A+-\x1b[D");
        ASSERT_TRUE(parser.NextAction(false) == ConsoleKeyAction::PanUp);
        ASSERT_TRUE(parser.NextAction(false) == ConsoleKeyAction::ZoomInStep);
        ASSERT_TRUE(parser.NextAction(false) == ConsoleKeyAction::ZoomOutStep);
        ASSERT_TRUE(parser.NextAction(false) == ConsoleKeyAction::PanLeft);

        // Bare Escape flushed after timeout maps to Quit.
        parser.Feed("\x1b");
        ASSERT_TRUE(parser.HasPendingEscape());
        ASSERT_TRUE(parser.NextAction(true) == ConsoleKeyAction::Quit);
        ASSERT_FALSE(parser.HasBufferedBytes());

        // Malformed CSI interrupted by Ctrl+C (\x03) or a new CSI arrow must preserve the interrupting sequence.
        parser.Feed("\x1b[1\x03");
        ASSERT_FALSE(parser.HasPendingEscape());
        ASSERT_TRUE(parser.NextAction(false) == ConsoleKeyAction::Quit);
        parser.Feed("\x1b[\x1b[A");
        ASSERT_FALSE(parser.HasPendingEscape());
        ASSERT_TRUE(parser.NextAction(false) == ConsoleKeyAction::PanUp);
        ASSERT_FALSE(parser.HasBufferedBytes());
    }

    // 2. ResetView clears toggled auto-target and restores initial direction; NextFractal syncs iterations.
    {
        ConsoleAsciiOptions opts;
        opts.autoTarget = false;
        opts.zoomIn = true;
        opts.autoScaleIterations = true;
        opts.baseIterations = 300;
        opts.useGpu = false;

        ConsoleAsciiSession session(opts, 40, 14);
        ASSERT_TRUE(session.ApplyKeyAction(ConsoleKeyAction::ToggleAutoTarget));
        ASSERT_TRUE(session.ApplyKeyAction(ConsoleKeyAction::ToggleDirection));
        ASSERT_TRUE(session.IsAutoTarget());
        ASSERT_FALSE(session.IsZoomIn());

        ASSERT_TRUE(session.ApplyKeyAction(ConsoleKeyAction::ResetView));
        ASSERT_FALSE(session.IsAutoTarget());
        ASSERT_TRUE(session.IsZoomIn());

        // ZoomInStep / ZoomOutStep must zoom around exact center with zero BigFloat drift.
        const BigFloat centerXBefore = session.Config().hpCenterX;
        const BigFloat centerYBefore = session.Config().hpCenterY;
        const double zoomBefore = session.Config().zoom;
        for (int i = 0; i < 6; ++i)
        {
            ASSERT_TRUE(session.ApplyKeyAction(ConsoleKeyAction::ZoomInStep));
            ASSERT_TRUE(session.Config().hpCenterX == centerXBefore);
            ASSERT_TRUE(session.Config().hpCenterY == centerYBefore);
        }
        const int deepIters = session.Config().maxIterations;
        for (int i = 0; i < 6; ++i)
        {
            ASSERT_TRUE(session.ApplyKeyAction(ConsoleKeyAction::ZoomOutStep));
            ASSERT_TRUE(session.Config().hpCenterX == centerXBefore);
            ASSERT_TRUE(session.Config().hpCenterY == centerYBefore);
        }
        ASSERT_NEAR(zoomBefore, session.Config().zoom, 1e-12);

        // Zoom deep again so iterations grow, then switch fractal via NextFractal and confirm iterations re-sync.
        for (int i = 0; i < 6; ++i)
        {
            ASSERT_TRUE(session.ApplyKeyAction(ConsoleKeyAction::ZoomInStep));
        }
        ASSERT_TRUE(session.ApplyKeyAction(ConsoleKeyAction::NextFractal));
        const int expectedAfterSwitch = FractalEngine::RecommendMaxIterations(
            session.Config().zoom, session.Config().fractalType, opts.baseIterations);
        ASSERT_EQ(expectedAfterSwitch, session.Config().maxIterations);
        ASSERT_LE(session.Config().maxIterations, deepIters);
    }
}

TEST_CASE(ConsoleAscii, TemporalCacheInvalidatesOnInteriorColoringModeChange)
{
    // Render solid interior (black/spaces) into temporal history, then render a high-contrast colored-interior
    // checkerboard at the same viewport:
    // - Negative control (unchanged interiorColoringMode): dark history blends into bright cells (!= fresh).
    // - Positive check (interiorColoringMode changed Solid -> InteriorDistance): history invalidates (== fresh).
    const int cols = 8;
    const int rows = 4;
    const size_t n = static_cast<size_t>(cols) * static_cast<size_t>(rows);
    const std::string ramp = GetAsciiCharset(AsciiCharsetPreset::Standard);

    FractalConfig solidCfg;
    solidCfg.width = cols;
    solidCfg.height = rows;
    solidCfg.SetCenter(-0.15, 0.0);
    solidCfg.zoom = 10.0;
    solidCfg.interiorColoringMode = InteriorColoringMode::Solid;

    const std::vector<float> solidIters(n, -1.0f);
    const std::vector<uint32_t> solidPixels(n, 0xFF000000u);

    std::vector<float> coloredIters(n, EncodeInteriorPotential(0.0));
    std::vector<uint32_t> coloredPixels(n, 0xFF202020u);
    for (int ry = 0; ry < rows; ++ry)
    {
        for (int cx = 0; cx < cols; ++cx)
        {
            const size_t idx = static_cast<size_t>(ry) * static_cast<size_t>(cols) + static_cast<size_t>(cx);
            if (((ry + cx) & 1) == 0)
            {
                coloredIters[idx] = EncodeInteriorPotential(0.95);
                coloredPixels[idx] = 0xFFF0F0F0u;
            }
        }
    }

    FractalConfig coloredCfg = solidCfg;
    coloredCfg.interiorColoringMode = InteriorColoringMode::InteriorDistance;

    const std::string freshColored = RenderAsciiFrameStabilized(
        coloredIters, coloredPixels, coloredCfg, cols, rows, ramp, AsciiColorMode::None, nullptr);

    // Negative control: same interiorColoringMode retains history and blends dark history into bright cells.
    AsciiTemporalState sameModeState{};
    const std::string solidFrame = RenderAsciiFrameStabilized(
        solidIters, solidPixels, solidCfg, cols, rows, ramp, AsciiColorMode::None, &sameModeState);
    ASSERT_TRUE(sameModeState.valid);
    const std::string blendedWithoutModeChange = RenderAsciiFrameStabilized(
        coloredIters, coloredPixels, solidCfg, cols, rows, ramp, AsciiColorMode::None, &sameModeState);
    ASSERT_FALSE(blendedWithoutModeChange == freshColored);

    // Positive check: changing interiorColoringMode invalidates history and matches freshColored exactly.
    AsciiTemporalState switchState{};
    (void)RenderAsciiFrameStabilized(
        solidIters, solidPixels, solidCfg, cols, rows, ramp, AsciiColorMode::None, &switchState);
    ASSERT_TRUE(switchState.valid);
    const std::string afterModeSwitch = RenderAsciiFrameStabilized(
        coloredIters, coloredPixels, coloredCfg, cols, rows, ramp, AsciiColorMode::None, &switchState);

    ASSERT_FALSE(freshColored == solidFrame);
    ASSERT_TRUE(afterModeSwitch == freshColored);
}

TEST_CASE(ConsoleAscii, TerminalHelpersSupersampleAndHudFormatting)
{
    // 1. MapAsciiCharToKeyAction maps navigation, toggle, quit, and unknown keys accurately.
    ASSERT_TRUE(detail::MapAsciiCharToKeyAction('q') == ConsoleKeyAction::Quit);
    ASSERT_TRUE(detail::MapAsciiCharToKeyAction(3) == ConsoleKeyAction::Quit);
    ASSERT_TRUE(detail::MapAsciiCharToKeyAction(' ') == ConsoleKeyAction::ToggleAutoZoom);
    ASSERT_TRUE(detail::MapAsciiCharToKeyAction('w') == ConsoleKeyAction::PanUp);
    ASSERT_TRUE(detail::MapAsciiCharToKeyAction('s') == ConsoleKeyAction::PanDown);
    ASSERT_TRUE(detail::MapAsciiCharToKeyAction('a') == ConsoleKeyAction::PanLeft);
    ASSERT_TRUE(detail::MapAsciiCharToKeyAction('d') == ConsoleKeyAction::PanRight);
    ASSERT_TRUE(detail::MapAsciiCharToKeyAction('+') == ConsoleKeyAction::ZoomInStep);
    ASSERT_TRUE(detail::MapAsciiCharToKeyAction('-') == ConsoleKeyAction::ZoomOutStep);
    ASSERT_TRUE(detail::MapAsciiCharToKeyAction('c') == ConsoleKeyAction::CycleColorMode);
    ASSERT_TRUE(detail::MapAsciiCharToKeyAction('m') == ConsoleKeyAction::CycleCharset);
    ASSERT_TRUE(detail::MapAsciiCharToKeyAction('h') == ConsoleKeyAction::ToggleHud);
    ASSERT_TRUE(detail::MapAsciiCharToKeyAction('r') == ConsoleKeyAction::ResetView);
    ASSERT_TRUE(detail::MapAsciiCharToKeyAction('z') == ConsoleKeyAction::None);

    // 2. ComputeHudRowCount and ResolveColorMode cover interactive, non-interactive, and small terminal sizes.
    ASSERT_EQ(0, detail::ComputeHudRowCount(24, false, true));
    ASSERT_EQ(1, detail::ComputeHudRowCount(24, true, false));
    ASSERT_EQ(2, detail::ComputeHudRowCount(24, true, true));
    ASSERT_LE(detail::ComputeHudRowCount(5, true, true), 1);

    ASSERT_TRUE(detail::ResolveColorMode(AsciiColorMode::Auto, true, true) == AsciiColorMode::TrueColor);
    ASSERT_TRUE(detail::ResolveColorMode(AsciiColorMode::Auto, false, true) == AsciiColorMode::None);
    ASSERT_TRUE(detail::ResolveColorMode(AsciiColorMode::Auto, true, false) == AsciiColorMode::None);
    ASSERT_TRUE(detail::ResolveColorMode(AsciiColorMode::Ansi256, false, false) == AsciiColorMode::Ansi256);
    ASSERT_TRUE(detail::ResolveColorMode(AsciiColorMode::None, true, true) == AsciiColorMode::None);

    // 3. ComputeAsciiSupersampleDimensions produces >= 2x supersampled dimensions with aspect correction.
    int ssW = 0, ssH = 0;
    ComputeAsciiSupersampleDimensions(40, 20, 2.0, ssW, ssH);
    ASSERT_GE(ssW, 80);
    ASSERT_GE(ssH, 80);

    // 4. FormatConsoleHudPrimaryLine and FormatConsoleHudControlsLine respect column clipping.
    FractalConfig hudCfg;
    hudCfg.fractalType = FractalType::BurningShip;
    hudCfg.zoom = 123.45;
    hudCfg.maxIterations = 500;
    ColorTheme hudTheme(PresetTheme::Inferno);
    ConsoleFrameStats stats{};
    stats.isZooming = true;
    stats.zoomIn = true;
    stats.autoTarget = true;
    stats.actualFps = 24.0;

    const std::string wideHud = FormatConsoleHudPrimaryLine(hudCfg, hudTheme, stats, 120);
    ASSERT_LE(wideHud.size(), static_cast<size_t>(120));
    ASSERT_TRUE(wideHud.find("Burning Ship") != std::string::npos);
    ASSERT_TRUE(wideHud.find("AUTO-ZOOM") != std::string::npos);

    const std::string narrowHud = FormatConsoleHudPrimaryLine(hudCfg, hudTheme, stats, 24);
    ASSERT_LE(narrowHud.size(), static_cast<size_t>(24));
    const std::string controls = FormatConsoleHudControlsLine(30);
    ASSERT_LE(controls.size(), static_cast<size_t>(30));
    ASSERT_FALSE(controls.empty());
}
