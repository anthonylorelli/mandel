#include "pch.h"
#include "TestHarness.h"
#include "ColorTheme.h"
#include "FramePresentation.h"
#include "GpuFractalSolver.h"
#include "GpuSolverTypes.h"
#include "FractalEngine.h"
#include "MovieExport.h"
#include "MoviePlan.h"
#include "MovieZoomPyramid.h"
#include <cstdlib>
#include <limits>
#include <thread>

using namespace Fractal;

namespace
{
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

    void AssertValidSubpixels(const std::vector<SubpixelSamples>& samples, size_t totalPixels)
    {
        for (size_t i = 0; i < samples.size(); ++i)
        {
            ASSERT_LT(samples[i].pixelIndex, totalPixels);
            ASSERT_GT(samples[i].weight, 0.0f);
            ASSERT_LE(samples[i].weight, 1.0f);
            if (i > 0)
            {
                ASSERT_LT(samples[i - 1].pixelIndex, samples[i].pixelIndex);
            }
            for (float v : samples[i].iterations)
            {
                ASSERT_TRUE(std::isfinite(v));
            }
        }
    }

    void CompareCpuAndGpuRender(
        FractalEngine& cpu,
        FractalEngine& gpu,
        const FractalConfig& cfg,
        double maxFilteredError = 4.5)
    {
        std::vector<float> cpuIters, gpuIters;
        std::vector<SubpixelSamples> cpuSubs, gpuSubs;
        cpu.Compute(cfg, cpuIters, nullptr, &cpuSubs);
        gpu.Compute(cfg, gpuIters, nullptr, &gpuSubs);

        const size_t total = static_cast<size_t>(cfg.width) * static_cast<size_t>(cfg.height);
        ASSERT_EQ(total, cpuIters.size());
        ASSERT_EQ(total, gpuIters.size());
        AssertValidSubpixels(gpuSubs, total);

        PaletteSettings pal{};
        std::vector<uint32_t> cpuPixels(total), gpuPixels(total);
        pal.theme.Recolor(cpuIters, cpuPixels.data(), total, pal, RecolorContext{ cfg.fractalType, cfg.width, &cpuSubs, false });
        pal.theme.Recolor(gpuIters, gpuPixels.data(), total, pal, RecolorContext{ cfg.fractalType, cfg.width, &gpuSubs, false });

        const double err = FilteredPixelError(cpuPixels, gpuPixels, cfg.width, cfg.height);
        ASSERT_LT(err, maxFilteredError);
    }
}

TEST_CASE(Gpu, ShallowShadersMatchCpuAcrossAllFormulasAndJulia)
{
    FractalEngine cpu(ExecutionMode::Automatic);
    FractalEngine gpu(ExecutionMode::Gpu, true);
    ASSERT_TRUE(gpu.IsGpuAvailable());

    for (FractalType type : GetAllFractalTypes())
    {
        const auto& overview = GetBookmarks(type).front();
        for (bool smooth : { true, false })
        {
            FractalConfig cfg;
            cfg.fractalType = type;
            cfg.width = 129;
            cfg.height = 97;
            cfg.SetCenter(overview.centerX, overview.centerY);
            cfg.zoom = std::min(overview.zoom, 4.0);
            cfg.maxIterations = 256;
            cfg.smooth = smooth;
            CompareCpuAndGpuRender(cpu, gpu, cfg, smooth ? 4.5 : 5.5);
        }
    }

    // Shallow Julia sets for Mandelbrot and Burning Ship
    {
        FractalConfig juliaM;
        juliaM.fractalType = FractalType::Mandelbrot;
        juliaM.juliaSet = true;
        juliaM.juliaX = BigFloat(-0.8);
        juliaM.juliaY = BigFloat(0.156);
        juliaM.width = 129;
        juliaM.height = 97;
        juliaM.SetCenter(0.0, 0.0);
        juliaM.zoom = 1.2;
        juliaM.maxIterations = 256;
        juliaM.smooth = true;
        CompareCpuAndGpuRender(cpu, gpu, juliaM, 4.5);

        FractalConfig juliaBs = juliaM;
        juliaBs.fractalType = FractalType::BurningShip;
        juliaBs.juliaX = BigFloat(-1.755);
        juliaBs.juliaY = BigFloat(-0.028);
        CompareCpuAndGpuRender(cpu, gpu, juliaBs, 5.0);
    }
}

TEST_CASE(Gpu, PerturbationAndBlaShadersMatchCpuFromMidToUltraDeepZoom)
{
    FractalEngine cpu(ExecutionMode::Automatic);
    FractalEngine gpu(ExecutionMode::Gpu, true);
    ASSERT_TRUE(gpu.IsGpuAvailable());

    const BigFloat seahorseX("-0.743643887037158704752191506114774");
    const BigFloat seahorseY("0.131825904205311970493132056385139");
    const BigFloat needleX("-1.74975914513036651613063305841522638950626266680180909383610018508190914266589615");
    const BigFloat needleY("0.00000000368513794929231850000185950626266680180909383610018508190914266589615");

    // 1. Mid-zoom LDS perturbation (zoom = 8.5e4)
    {
        FractalConfig cfg;
        cfg.width = 129;
        cfg.height = 97;
        cfg.SetCenter(seahorseX, seahorseY);
        cfg.zoom = 8.5e4;
        cfg.maxIterations = 800;
        cfg.smooth = true;
        CompareCpuAndGpuRender(cpu, gpu, cfg, 4.5);
    }

    // 2. Deep-zoom LDS + float32 BLA perturbation (zoom = 1e16 and 1e28)
    for (double zoom : { 1e16, 1e28 })
    {
        FractalConfig cfg;
        cfg.width = 129;
        cfg.height = 97;
        cfg.SetCenter(seahorseX, seahorseY);
        cfg.zoom = zoom;
        cfg.maxIterations = 1400;
        cfg.smooth = true;
        CompareCpuAndGpuRender(cpu, gpu, cfg, 4.5);
    }

    // 3. Ultra-deep FloatExp + FloatExp BLA perturbation (zoom = 1e60 and 1e150)
    {
        FractalConfig cfg;
        cfg.width = 97;
        cfg.height = 73;
        cfg.SetCenter(needleX, needleY);
        cfg.zoom = 1e60;
        cfg.maxIterations = 2000;
        cfg.smooth = true;
        CompareCpuAndGpuRender(cpu, gpu, cfg, 4.5);

        FractalConfig tip;
        tip.width = 65;
        tip.height = 49;
        tip.SetCenter(0.0, 1.0);
        tip.zoom = 1e150;
        tip.maxIterations = 1200;
        tip.smooth = true;
        CompareCpuAndGpuRender(cpu, gpu, tip, 4.5);
    }

    // 4. Non-Mandelbrot GPU perturbation formulas & seamless CPU fallback
    for (FractalType type : { FractalType::BurningShip, FractalType::Tricorn, FractalType::Celtic,
                              FractalType::Buffalo, FractalType::CubicMultibrot,
                              FractalType::Phoenix, FractalType::Newton })
    {
        const auto& bm = GetBookmarks(type);
        const auto& loc = (bm.size() > 1) ? bm[1] : bm.front();
        for (double zoom : { 400.0, 2e6 })
        {
            FractalConfig cfg;
            cfg.fractalType = type;
            cfg.width = 97;
            cfg.height = 73;
            cfg.SetCenter(loc.centerX, loc.centerY);
            cfg.zoom = zoom;
            cfg.maxIterations = 400;
            cfg.smooth = true;
            CompareCpuAndGpuRender(cpu, gpu, cfg, 4.5);
        }
    }

    // Uniform deep interior must be exact -1.0f with zero subpixel refinements
    {
        FractalConfig interior;
        interior.width = 65;
        interior.height = 49;
        interior.SetCenter(0.0, 0.0);
        interior.zoom = 1e40;
        interior.maxIterations = 600;
        std::vector<float> iters;
        std::vector<SubpixelSamples> subs;
        gpu.Compute(interior, iters, nullptr, &subs);
        ASSERT_TRUE(subs.empty());
        for (float v : iters) ASSERT_EQ(-1.0f, v);
    }

    // Pre-canceled token clears any pre-existing subpixels
    {
        FractalConfig cfg;
        cfg.width = 128;
        cfg.height = 96;
        cfg.SetCenter(-0.75, 0.1);
        cfg.zoom = 100.0;
        cfg.maxIterations = 500;
        ASSERT_TRUE(gpu.CanUseGpu(cfg));
        std::atomic<bool> cancel{ true };
        std::vector<float> iters;
        std::vector<SubpixelSamples> subs{ { 0, 1.0f, { 1.0f, 2.0f, 3.0f, 4.0f } } };
        gpu.Compute(cfg, iters, &cancel, &subs);
        ASSERT_TRUE(subs.empty());
    }
}

TEST_CASE(Gpu, MovieRenderMatchesCpuAndRemainsBandIndependent)
{
    MoviePlan gpuPlan;
    gpuPlan.width = 96;
    gpuPlan.height = 64;
    gpuPlan.fps = 24;
    gpuPlan.seconds = 1;
    gpuPlan.motionSmoothing = true;
    gpuPlan.useGpu = true;
    gpuPlan.start.SetCenter(
        BigFloat("-0.743643887037158704752191506114774"),
        BigFloat("0.131825904205311970493132056385139"));
    gpuPlan.targetX = gpuPlan.start.hpCenterX;
    gpuPlan.targetY = gpuPlan.start.hpCenterY;
    gpuPlan.start.zoom = 2.0;
    gpuPlan.endZoom = 1e20;
    gpuPlan.start.maxIterations = 900;

    MoviePlan cpuPlan = gpuPlan;
    cpuPlan.useGpu = false;

    std::atomic<bool> cancel{};
    FractalEngine sharedGpu(ExecutionMode::Gpu, true);
    FractalEngine sharedCpu(ExecutionMode::Automatic);

    for (double frame : { 0.0, 8.0, 18.0, 23.0 })
    {
        const auto gpuWhole = RenderMovieFrame(gpuPlan, frame, cancel, {}, gpuPlan.height, &sharedGpu);
        const auto gpuBanded = RenderMovieFrame(gpuPlan, frame, cancel, {}, 8, &sharedGpu);
        const auto cpuWhole = RenderMovieFrame(cpuPlan, frame, cancel, {}, cpuPlan.height, &sharedCpu);

        ASSERT_EQ(gpuWhole.size(), gpuBanded.size());
        for (size_t i = 0; i < gpuWhole.size(); ++i)
        {
            for (int shift : { 0, 8, 16 })
            {
                ASSERT_NEAR((gpuWhole[i] >> shift) & 255, (gpuBanded[i] >> shift) & 255, 1);
            }
        }

        const double err = FilteredPixelError(cpuWhole, gpuWhole, gpuPlan.width, gpuPlan.height);
        ASSERT_LT(err, 4.5);
    }

    // Combined pan + zoom camera trajectory exercises shiftX, shiftY, and scale shutter taps
    {
        MoviePlan panZoomPlan = gpuPlan;
        panZoomPlan.start.SetCenter(-0.75, 0.08);
        panZoomPlan.targetX = BigFloat("-0.743643887037158704752191506114774");
        panZoomPlan.targetY = BigFloat("0.131825904205311970493132056385139");
        panZoomPlan.start.zoom = 10.0;
        panZoomPlan.endZoom = 1e6;
        panZoomPlan.start.maxIterations = 500;

        MoviePlan panZoomCpu = panZoomPlan;
        panZoomCpu.useGpu = false;

        const auto gpuWhole = RenderMovieFrame(panZoomPlan, 6.0, cancel, {}, panZoomPlan.height, &sharedGpu);
        const auto gpuBanded = RenderMovieFrame(panZoomPlan, 6.0, cancel, {}, 8, &sharedGpu);
        const auto cpuWhole = RenderMovieFrame(panZoomCpu, 6.0, cancel, {}, panZoomCpu.height, &sharedCpu);

        ASSERT_EQ(gpuWhole.size(), gpuBanded.size());
        for (size_t i = 0; i < gpuWhole.size(); ++i)
        {
            for (int shift : { 0, 8, 16 })
            {
                ASSERT_NEAR((gpuWhole[i] >> shift) & 255, (gpuBanded[i] >> shift) & 255, 1);
            }
        }
        ASSERT_LT(FilteredPixelError(cpuWhole, gpuWhole, panZoomPlan.width, panZoomPlan.height), 4.5);
    }
}

TEST_CASE(Gpu, FusedMoviePostProcessCoversThemesNewtonDeepExpAndNoSmoothing)
{
    std::atomic<bool> cancel{};
    FractalEngine sharedGpu(ExecutionMode::Gpu, true);
    FractalEngine sharedCpu(ExecutionMode::Automatic);
    ASSERT_TRUE(sharedGpu.IsGpuAvailable());

    auto verifyMoviePlan = [&](MoviePlan gpuPlan, double frame, double maxErr = 4.5)
    {
        MoviePlan cpuPlan = gpuPlan;
        cpuPlan.useGpu = false;

        const auto gpuWhole = RenderMovieFrame(gpuPlan, frame, cancel, {}, gpuPlan.height, &sharedGpu);
        const auto gpuBanded = RenderMovieFrame(gpuPlan, frame, cancel, {}, 7, &sharedGpu);
        const auto cpuWhole = RenderMovieFrame(cpuPlan, frame, cancel, {}, cpuPlan.height, &sharedCpu);

        ASSERT_EQ(static_cast<size_t>(gpuPlan.width) * static_cast<size_t>(gpuPlan.height), gpuWhole.size());
        ASSERT_EQ(gpuWhole.size(), gpuBanded.size());
        for (size_t i = 0; i < gpuWhole.size(); ++i)
        {
            for (int shift : { 0, 8, 16 })
            {
                ASSERT_NEAR((gpuWhole[i] >> shift) & 255, (gpuBanded[i] >> shift) & 255, 1);
            }
        }

        const double err = FilteredPixelError(cpuWhole, gpuWhole, gpuPlan.width, gpuPlan.height);
        ASSERT_LT(err, maxErr);
    };

    // 1. Custom theme (Inferno), invert=true, custom frequency/phase/interior, motionSmoothing=false & true
    for (bool smoothMotion : { false, true })
    {
        MoviePlan plan;
        plan.width = 97;
        plan.height = 65;
        plan.fps = 24;
        plan.seconds = 1;
        plan.motionSmoothing = smoothMotion;
        plan.useGpu = true;
        plan.palette.theme = ColorTheme(PresetTheme::Inferno);
        plan.palette.frequency = 2.3f;
        plan.palette.phaseOffset = 0.37f;
        plan.palette.invert = true;
        plan.palette.interiorColor = 0xFF123456;
        plan.start.SetCenter(
            BigFloat("-0.743643887037158704752191506114774"),
            BigFloat("0.131825904205311970493132056385139"));
        plan.targetX = plan.start.hpCenterX;
        plan.targetY = plan.start.hpCenterY;
        plan.start.zoom = 50.0;
        plan.endZoom = 1e14;
        plan.start.maxIterations = 900;
        verifyMoviePlan(plan, 12.0, 4.5);
    }

    // 2. Shallow Newton root shading + SameBasin boundary detection + GPU 4x subpixels
    {
        MoviePlan newtonPlan;
        newtonPlan.width = 96;
        newtonPlan.height = 64;
        newtonPlan.fps = 24;
        newtonPlan.seconds = 1;
        newtonPlan.motionSmoothing = true;
        newtonPlan.useGpu = true;
        newtonPlan.palette.theme = ColorTheme(PresetTheme::Psychedelic);
        newtonPlan.palette.frequency = 1.7f;
        newtonPlan.palette.phaseOffset = 0.21f;
        newtonPlan.start.fractalType = FractalType::Newton;
        newtonPlan.start.SetCenter(0.0, 0.0);
        newtonPlan.targetX = BigFloat(0.0);
        newtonPlan.targetY = BigFloat(0.0);
        newtonPlan.start.zoom = 1.0;
        newtonPlan.endZoom = 8.0;
        newtonPlan.start.maxIterations = 256;
        verifyMoviePlan(newtonPlan, 10.0, 4.5);
    }

    // 3. Burning Ship perturbation + Viridis theme + fused GPU resolve
    {
        const auto& bm = GetBookmarks(FractalType::BurningShip);
        const auto& loc = (bm.size() > 1) ? bm[1] : bm.front();
        MoviePlan shipPlan;
        shipPlan.width = 96;
        shipPlan.height = 64;
        shipPlan.fps = 24;
        shipPlan.seconds = 1;
        shipPlan.motionSmoothing = true;
        shipPlan.useGpu = true;
        shipPlan.palette.theme = ColorTheme(PresetTheme::Viridis);
        shipPlan.start.fractalType = FractalType::BurningShip;
        shipPlan.start.SetCenter(loc.centerX, loc.centerY);
        shipPlan.targetX = shipPlan.start.hpCenterX;
        shipPlan.targetY = shipPlan.start.hpCenterY;
        shipPlan.start.zoom = 100.0;
        shipPlan.endZoom = 5e4;
        shipPlan.start.maxIterations = 600;
        verifyMoviePlan(shipPlan, 14.0, 4.5);
    }

    // 4. Ultra-deep FloatExp + FloatExp BLA (1e45) + fused GPU resolve
    {
        MoviePlan deepPlan;
        deepPlan.width = 81;
        deepPlan.height = 57;
        deepPlan.fps = 24;
        deepPlan.seconds = 1;
        deepPlan.motionSmoothing = true;
        deepPlan.useGpu = true;
        deepPlan.palette.theme = ColorTheme(PresetTheme::Cyberpunk);
        deepPlan.start.SetCenter(
            BigFloat("-1.74975914513036651613063305841522638950626266680180909383610018508190914266589615"),
            BigFloat("0.00000000368513794929231850000185950626266680180909383610018508190914266589615"));
        deepPlan.targetX = deepPlan.start.hpCenterX;
        deepPlan.targetY = deepPlan.start.hpCenterY;
        deepPlan.start.zoom = 1e35;
        deepPlan.endZoom = 1e50;
        deepPlan.start.maxIterations = 1500;
        verifyMoviePlan(deepPlan, 12.0, 4.5);
    }

    // 5. >32M boundary check and strip-based readback + CPU shutter fallback (!movieFullFrameAccum)
    {
        ASSERT_EQ(32ULL * 1024 * 1024, sharedGpu.GetGpuFullFrameAccumMaxPixels());
        ASSERT_TRUE(sharedGpu.BeginGpuMovieFrame(8192, 4097, false)); // 33,562,624 > 32M
        ASSERT_FALSE(sharedGpu.LastGpuMovieFrameUsedFullAccum());
        uint32_t dummyPixel = 0;
        ASSERT_TRUE(sharedGpu.FinishGpuMovieFrame(8192, 4097, &dummyPixel, nullptr));

        sharedGpu.SetGpuFullFrameAccumMaxPixels(16ULL * 1024 * 1024);

        MoviePlan stripPlan;
        stripPlan.width = 4096;
        stripPlan.height = 4097; // 16,781,312 pixels > 16M override cap
        stripPlan.fps = 24;
        stripPlan.seconds = 1;
        stripPlan.motionSmoothing = true;
        stripPlan.useGpu = true;
        stripPlan.palette.theme = ColorTheme(PresetTheme::Inferno);
        stripPlan.start.SetCenter(-0.75, 0.1);
        stripPlan.targetX = BigFloat(-0.75);
        stripPlan.targetY = BigFloat(0.1);
        stripPlan.start.zoom = 2.0;
        stripPlan.endZoom = 8.0;
        stripPlan.start.maxIterations = 64;

        const auto stripDefault = RenderMovieFrame(stripPlan, 6.0, cancel, {}, stripPlan.height, &sharedGpu);
        ASSERT_FALSE(sharedGpu.LastGpuMovieFrameUsedFullAccum());
        const auto stripFine = RenderMovieFrame(stripPlan, 6.0, cancel, {}, 512, &sharedGpu);
        ASSERT_FALSE(sharedGpu.LastGpuMovieFrameUsedFullAccum());
        sharedGpu.SetGpuFullFrameAccumMaxPixels(0);

        ASSERT_EQ(static_cast<size_t>(stripPlan.width) * static_cast<size_t>(stripPlan.height), stripDefault.size());
        ASSERT_EQ(stripDefault.size(), stripFine.size());
        for (size_t i = 0; i < stripDefault.size(); i += 997)
        {
            for (int shift : { 0, 8, 16 })
            {
                ASSERT_NEAR((stripDefault[i] >> shift) & 255, (stripFine[i] >> shift) & 255, 1);
            }
        }
    }
}

TEST_CASE(Gpu, MultiPassCompactionAndUltraDeepBlaMatchCpu)
{
    std::atomic<bool> cancel{};
    FractalEngine sharedGpu(ExecutionMode::Gpu, true);
    FractalEngine sharedCpu(ExecutionMode::Automatic);
    ASSERT_TRUE(sharedGpu.IsGpuAvailable());

    auto verifyDeepMovie = [&](MoviePlan gpuPlan, double frame)
    {
        MoviePlan cpuPlan = gpuPlan;
        cpuPlan.useGpu = false;

        const auto gpuWhole = RenderMovieFrame(gpuPlan, frame, cancel, {}, gpuPlan.height, &sharedGpu);
        const auto gpuBanded = RenderMovieFrame(gpuPlan, frame, cancel, {}, 11, &sharedGpu);
        const auto cpuWhole = RenderMovieFrame(cpuPlan, frame, cancel, {}, cpuPlan.height, &sharedCpu);

        ASSERT_EQ(static_cast<size_t>(gpuPlan.width) * static_cast<size_t>(gpuPlan.height), gpuWhole.size());
        ASSERT_EQ(gpuWhole.size(), gpuBanded.size());
        for (size_t i = 0; i < gpuWhole.size(); ++i)
        {
            for (int shift : { 0, 8, 16 })
            {
                ASSERT_NEAR((gpuWhole[i] >> shift) & 255, (gpuBanded[i] >> shift) & 255, 1);
            }
        }
        ASSERT_LT(FilteredPixelError(cpuWhole, gpuWhole, gpuPlan.width, gpuPlan.height), 4.5);
    };

    // 1. Multi-pass PerturbLdsBla (maxIterations = 3500 > 2048) at zoom = 1e18 + zoom-out BLA reuse
    {
        MoviePlan ldsMulti;
        ldsMulti.width = 81;
        ldsMulti.height = 57;
        ldsMulti.fps = 24;
        ldsMulti.seconds = 1;
        ldsMulti.motionSmoothing = false;
        ldsMulti.useGpu = true;
        ldsMulti.start.SetCenter(
            BigFloat("-0.743643887037158704752191506114774"),
            BigFloat("0.131825904205311970493132056385139"));
        ldsMulti.targetX = ldsMulti.start.hpCenterX;
        ldsMulti.targetY = ldsMulti.start.hpCenterY;
        ldsMulti.start.zoom = 2e18;
        ldsMulti.endZoom = 1e18; // zoom-out exercises cMax headroom reuse
        ldsMulti.start.maxIterations = 3500;
        verifyDeepMovie(ldsMulti, 0.0);
        verifyDeepMovie(ldsMulti, 12.0);
    }

    // 2. Multi-pass PerturbDeepExp (maxIterations = 3500 > 2048) at zoom = 1e45 and ultra-deep 1e180
    {
        MoviePlan deepMulti;
        deepMulti.width = 65;
        deepMulti.height = 49;
        deepMulti.fps = 24;
        deepMulti.seconds = 1;
        deepMulti.motionSmoothing = true;
        deepMulti.useGpu = true;
        deepMulti.start.SetCenter(
            BigFloat("-1.74975914513036651613063305841522638950626266680180909383610018508190914266589615"),
            BigFloat("0.00000000368513794929231850000185950626266680180909383610018508190914266589615"));
        deepMulti.targetX = deepMulti.start.hpCenterX;
        deepMulti.targetY = deepMulti.start.hpCenterY;
        deepMulti.start.zoom = 1e45;
        deepMulti.endZoom = 1e50;
        deepMulti.start.maxIterations = 3500;
        verifyDeepMovie(deepMulti, 10.0);

        MoviePlan ultraMulti = deepMulti;
        ultraMulti.start.SetCenter(0.0, 1.0);
        ultraMulti.targetX = BigFloat(0.0);
        ultraMulti.targetY = BigFloat(1.0);
        ultraMulti.start.zoom = 1e180;
        ultraMulti.endZoom = 1e185;
        ultraMulti.start.maxIterations = 3000;
        verifyDeepMovie(ultraMulti, 8.0);
    }
}

TEST_CASE(Gpu, InteractiveStrideAndMultiPassTryComputeMatchCpu)
{
    FractalEngine cpu(ExecutionMode::Automatic);
    FractalEngine gpu(ExecutionMode::Gpu, true);
    ASSERT_TRUE(gpu.IsGpuAvailable());

    auto verifyAnimMatchesFullCpu = [&](const FractalConfig& base, double maxErr = 4.5)
    {
        const FractalConfig animCfg = AnimationRenderConfig(base);
        ASSERT_EQ(2, animCfg.renderStride);

        // GPU evaluates renderStride > 1 at full precision, so compare against CPU renderStride = 1.
        FractalConfig fullCpuCfg = animCfg;
        fullCpuCfg.renderStride = 1;

        std::vector<float> cpuIters, gpuIters;
        std::vector<SubpixelSamples> cpuSubs, gpuSubs;
        cpu.Compute(fullCpuCfg, cpuIters, nullptr, &cpuSubs);
        gpu.Compute(animCfg, gpuIters, nullptr, &gpuSubs);

        const size_t total = static_cast<size_t>(animCfg.width) * static_cast<size_t>(animCfg.height);
        ASSERT_EQ(total, cpuIters.size());
        ASSERT_EQ(total, gpuIters.size());
        AssertValidSubpixels(gpuSubs, total);

        PaletteSettings pal{};
        std::vector<uint32_t> cpuPixels(total), gpuPixels(total);
        pal.theme.Recolor(cpuIters, cpuPixels.data(), total, pal, RecolorContext{ animCfg.fractalType, animCfg.width, &cpuSubs, false });
        pal.theme.Recolor(gpuIters, gpuPixels.data(), total, pal, RecolorContext{ animCfg.fractalType, animCfg.width, &gpuSubs, false });
        ASSERT_LT(FilteredPixelError(cpuPixels, gpuPixels, animCfg.width, animCfg.height), maxErr);
    };

    // 1. Shallow Mandelbrot, Julia, and mid-zoom interactive live-zoom frames (renderStride = 2)
    {
        FractalConfig shallow;
        shallow.width = 96;
        shallow.height = 72;
        shallow.maxIterations = 256;
        verifyAnimMatchesFullCpu(shallow);

        FractalConfig julia = shallow;
        julia.juliaSet = true;
        julia.juliaX = BigFloat(-0.8);
        julia.juliaY = BigFloat(0.156);
        julia.SetCenter(0.0, 0.0);
        julia.zoom = 1.2;
        verifyAnimMatchesFullCpu(julia);

        FractalConfig mid = shallow;
        mid.SetCenter(-0.7436438870371587, 0.13182590420531197);
        mid.zoom = 8.5e4;
        mid.maxIterations = 1200;
        verifyAnimMatchesFullCpu(mid);
    }

    // 2. Interactive single-sync multi-pass TryCompute (maxIterations > 2048) on PerturbLdsBla (1e18)
    {
        FractalConfig deepBla;
        deepBla.width = 81;
        deepBla.height = 57;
        deepBla.SetCenter(
            BigFloat("-0.743643887037158704752191506114774"),
            BigFloat("0.131825904205311970493132056385139"));
        deepBla.zoom = 1e18;
        deepBla.maxIterations = 3500;
        CompareCpuAndGpuRender(cpu, gpu, deepBla, 4.5);
        verifyAnimMatchesFullCpu(deepBla, 4.5);

        // Primary-only path (subpixelSamples == nullptr) must match CPU closely as well
        std::vector<float> cpuPrimary, gpuPrimaryOnly;
        cpu.Compute(deepBla, cpuPrimary, nullptr, nullptr);
        ASSERT_TRUE(gpu.CanUseGpu(deepBla));
        gpu.Compute(deepBla, gpuPrimaryOnly, nullptr, nullptr);
        ASSERT_EQ(cpuPrimary.size(), gpuPrimaryOnly.size());
        size_t matchedPrimary = 0;
        for (size_t i = 0; i < cpuPrimary.size(); ++i)
        {
            ASSERT_TRUE(std::isfinite(gpuPrimaryOnly[i]));
            if ((cpuPrimary[i] < 0.0f && gpuPrimaryOnly[i] < 0.0f) ||
                (cpuPrimary[i] >= 0.0f && gpuPrimaryOnly[i] >= 0.0f &&
                 std::abs(cpuPrimary[i] - gpuPrimaryOnly[i]) <= 2.0f))
            {
                ++matchedPrimary;
            }
        }
        ASSERT_GT(matchedPrimary, cpuPrimary.size() * 95 / 100);
    }

    // 3. Interactive single-sync multi-pass TryCompute (maxIterations > 2048) on PerturbDeepExp (1e50)
    {
        FractalConfig deepExp;
        deepExp.width = 65;
        deepExp.height = 49;
        deepExp.SetCenter(
            BigFloat("-1.74975914513036651613063305841522638950626266680180909383610018508190914266589615"),
            BigFloat("0.00000000368513794929231850000185950626266680180909383610018508190914266589615"));
        deepExp.zoom = 1e50;
        deepExp.maxIterations = 3000;
        CompareCpuAndGpuRender(cpu, gpu, deepExp, 4.5);
    }
}

TEST_CASE(Gpu, MultiPassSubpixelsMatchSinglePassAndCpu)
{
    std::atomic<bool> cancel{};
    FractalEngine cpu(ExecutionMode::Automatic);
    FractalEngine gpu(ExecutionMode::Gpu, true);
    ASSERT_TRUE(gpu.IsGpuAvailable());

    auto verifyScene = [&](const FractalConfig& cfg, double maxCpuErr)
    {
        std::vector<float> singleIters, multiIters, batchedIters;
        std::vector<SubpixelSamples> singleSubs, multiSubs, batchedSubs;

        // 1. Interactive TryCompute: single-pass vs multi-pass vs small-batch multi-pass
        gpu.SetGpuMultiPassSubpixelBatchLimit(0);
        gpu.SetGpuMultiPassSubpixelsEnabled(false);
        gpu.Compute(cfg, singleIters, nullptr, &singleSubs);

        gpu.SetGpuMultiPassSubpixelsEnabled(true);
        gpu.Compute(cfg, multiIters, nullptr, &multiSubs);

        gpu.SetGpuMultiPassSubpixelBatchLimit(256);
        gpu.Compute(cfg, batchedIters, nullptr, &batchedSubs);
        gpu.SetGpuMultiPassSubpixelBatchLimit(0);

        const size_t total = static_cast<size_t>(cfg.width) * static_cast<size_t>(cfg.height);
        ASSERT_EQ(total, singleIters.size());
        ASSERT_EQ(singleIters.size(), multiIters.size());
        ASSERT_EQ(singleIters.size(), batchedIters.size());
        ASSERT_GT(singleSubs.size(), static_cast<size_t>(64)); // Ensure multi-batch actually runs > 1 batch (64*4 = 256 rays)
        ASSERT_EQ(singleSubs.size(), multiSubs.size());
        ASSERT_EQ(singleSubs.size(), batchedSubs.size());
        AssertValidSubpixels(multiSubs, total);
        AssertValidSubpixels(batchedSubs, total);

        for (size_t i = 0; i < singleSubs.size(); ++i)
        {
            ASSERT_EQ(singleSubs[i].pixelIndex, multiSubs[i].pixelIndex);
            ASSERT_EQ(singleSubs[i].pixelIndex, batchedSubs[i].pixelIndex);
            ASSERT_NEAR(singleSubs[i].weight, multiSubs[i].weight, 1e-6f);
            ASSERT_NEAR(singleSubs[i].weight, batchedSubs[i].weight, 1e-6f);
            for (int c = 0; c < 4; ++c)
            {
                ASSERT_NEAR(singleSubs[i].iterations[c], multiSubs[i].iterations[c], 1e-4f);
                ASSERT_NEAR(singleSubs[i].iterations[c], batchedSubs[i].iterations[c], 1e-4f);
            }
        }

        // 2. Movie pipeline RenderMovieFrame: single-pass vs multi-pass vs multi-batch vs CPU
        MoviePlan plan;
        plan.width = cfg.width;
        plan.height = cfg.height;
        plan.fps = 24;
        plan.seconds = 1;
        plan.motionSmoothing = false;
        plan.useGpu = true;
        plan.start = cfg;
        plan.targetX = cfg.hpCenterX;
        plan.targetY = cfg.hpCenterY;
        plan.endZoom = cfg.zoom;

        gpu.SetGpuMultiPassSubpixelBatchLimit(0);
        gpu.SetGpuMultiPassSubpixelsEnabled(false);
        const auto singleMovie = RenderMovieFrame(plan, 0.0, cancel, {}, plan.height, &gpu);

        gpu.SetGpuMultiPassSubpixelsEnabled(true);
        const auto multiMovie = RenderMovieFrame(plan, 0.0, cancel, {}, plan.height, &gpu);

        gpu.SetGpuMultiPassSubpixelBatchLimit(256);
        const auto batchedMovie = RenderMovieFrame(plan, 0.0, cancel, {}, plan.height, &gpu);
        gpu.SetGpuMultiPassSubpixelBatchLimit(0);

        MoviePlan cpuPlan = plan;
        cpuPlan.useGpu = false;
        const auto cpuMovie = RenderMovieFrame(cpuPlan, 0.0, cancel, {}, cpuPlan.height, &cpu);

        ASSERT_EQ(total, singleMovie.size());
        ASSERT_TRUE(multiMovie == batchedMovie);
        ASSERT_LT(FilteredPixelError(singleMovie, multiMovie, cfg.width, cfg.height), 0.5);
        ASSERT_LT(FilteredPixelError(cpuMovie, multiMovie, cfg.width, cfg.height), maxCpuErr);
    };

    // PerturbLdsBla (framed period-16 minibrot at zoom = 1.5e17, maxIterations = 5000 > 2048)
    {
        FractalConfig cfg;
        cfg.width = 81;
        cfg.height = 57;
        cfg.SetCenter(
            BigFloat("-1.99999999655308045362110874015473483139206276235932946992201526"),
            BigFloat(0.0));
        cfg.zoom = 1.5e17;
        cfg.maxIterations = 5000;
        verifyScene(cfg, 4.5);
    }

    // PerturbDeepExp (framed period-40 minibrot at zoom = 1.5e46, maxIterations = 4500 > 2048)
    {
        FractalConfig cfg;
        cfg.width = 81;
        cfg.height = 57;
        cfg.SetCenter(
            BigFloat("-1.99999999999999999999998775408187877626974572395292894510228233"),
            BigFloat(0.0));
        cfg.zoom = 1.5e46;
        cfg.maxIterations = 4500;
        verifyScene(cfg, 4.5);
    }
}

TEST_CASE(Gpu, BenchmarkMultiPassSubpixelsDeepZoom)
{
    std::atomic<bool> cancel{};
    FractalEngine gpu(ExecutionMode::Gpu, true);
    ASSERT_TRUE(gpu.IsGpuAvailable());

    bool fullBench = false;
#if defined(_WIN32)
    char* envVal = nullptr;
    size_t envLen = 0;
    if (_dupenv_s(&envVal, &envLen, "FRACTAL_RUN_GPU_BENCH") == 0 && envVal)
    {
        fullBench = (envVal[0] == '1');
        std::free(envVal);
    }
#endif
    constexpr int trials = 3;

    auto medianOf = [](std::vector<double> vals) -> double
    {
        std::sort(vals.begin(), vals.end());
        return vals[vals.size() / 2];
    };

    auto runBench = [&](const char* label, const FractalConfig& cfg)
    {
        MoviePlan plan;
        plan.width = cfg.width;
        plan.height = cfg.height;
        plan.fps = 24;
        plan.seconds = 1;
        plan.motionSmoothing = false;
        plan.useGpu = true;
        plan.start = cfg;
        plan.targetX = cfg.hpCenterX;
        plan.targetY = cfg.hpCenterY;
        plan.endZoom = cfg.zoom;

        // Pre-warm shaders, reference orbit, and BLA table for both modes.
        gpu.PrepareDeepReference(cfg, &cancel);
        gpu.SetGpuMultiPassSubpixelsEnabled(false);
        const auto warmSingle = RenderMovieFrame(plan, 0.0, cancel, {}, plan.height, &gpu);
        gpu.SetGpuMultiPassSubpixelsEnabled(true);
        const auto warmMulti = RenderMovieFrame(plan, 0.0, cancel, {}, plan.height, &gpu);
        const size_t totalPixels = static_cast<size_t>(cfg.width) * static_cast<size_t>(cfg.height);
        ASSERT_EQ(totalPixels, warmSingle.size());
        ASSERT_EQ(totalPixels, warmMulti.size());
        ASSERT_LT(FilteredPixelError(warmSingle, warmMulti, cfg.width, cfg.height), 0.5);
        if (!fullBench)
        {
            return;
        }

        // Measure boundary subpixel count and primary-only baseline.
        std::vector<float> iters;
        std::vector<SubpixelSamples> subs;
        gpu.Compute(cfg, iters, nullptr, &subs);
        size_t interiorSubRays = 0;
        for (const auto& s : subs)
        {
            for (float v : s.iterations)
            {
                if (v < 0.0f) ++interiorSubRays;
            }
        }

        // Alternating A/B trials to minimize background scheduling drift.
        std::vector<double> singleMovieTimes, multiMovieTimes;
        std::vector<double> primaryOnlyTimes, singleComputeTimes, multiComputeTimes;

        for (int t = 0; t < trials; ++t)
        {
            const bool multiFirst = (t & 1) != 0;
            auto measureMovie = [&](bool multi) -> double
            {
                gpu.SetGpuMultiPassSubpixelsEnabled(multi);
                const auto t0 = std::chrono::steady_clock::now();
                auto px = RenderMovieFrame(plan, 0.0, cancel, {}, plan.height, &gpu);
                const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
                ASSERT_EQ(totalPixels, px.size());
                return ms;
            };
            auto measureCompute = [&](bool multi, bool withSubs) -> double
            {
                gpu.SetGpuMultiPassSubpixelsEnabled(multi);
                const auto t0 = std::chrono::steady_clock::now();
                gpu.Compute(cfg, iters, nullptr, withSubs ? &subs : nullptr);
                return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            };

            primaryOnlyTimes.push_back(measureCompute(true, false));
            if (multiFirst)
            {
                multiMovieTimes.push_back(measureMovie(true));
                singleMovieTimes.push_back(measureMovie(false));
                multiComputeTimes.push_back(measureCompute(true, true));
                singleComputeTimes.push_back(measureCompute(false, true));
            }
            else
            {
                singleMovieTimes.push_back(measureMovie(false));
                multiMovieTimes.push_back(measureMovie(true));
                singleComputeTimes.push_back(measureCompute(false, true));
                multiComputeTimes.push_back(measureCompute(true, true));
            }
        }
        gpu.SetGpuMultiPassSubpixelsEnabled(true);

        const double medPrimary = medianOf(primaryOnlyTimes);
        const double medSingleMovie = medianOf(singleMovieTimes);
        const double medMultiMovie = medianOf(multiMovieTimes);
        const double medSingleSub = std::max(0.01, medianOf(singleComputeTimes) - medPrimary);
        const double medMultiSub = std::max(0.01, medianOf(multiComputeTimes) - medPrimary);

        std::cout << "  [BENCH] " << label
                  << " | " << cfg.width << "x" << cfg.height
                  << " maxIter=" << cfg.maxIterations
                  << " subPix=" << subs.size() << "/" << totalPixels
                  << " (" << std::fixed << std::setprecision(1) << (100.0 * subs.size() / totalPixels) << "%)"
                  << " interiorRays=" << interiorSubRays << "/" << (subs.size() * 4)
                  << " | Movie single=" << medSingleMovie << "ms multi=" << medMultiMovie << "ms"
                  << " (" << std::setprecision(2) << (medSingleMovie / std::max(0.01, medMultiMovie)) << "x)"
                  << " | SubPass single=" << std::setprecision(1) << medSingleSub << "ms multi=" << medMultiSub << "ms"
                  << " (" << std::setprecision(2) << (medSingleSub / medMultiSub) << "x)\n";
    };

    // 1. PerturbLdsBla framed period-16 minibrot (zoom = 1.5e17, maxIter = 16000) — sharp interior/exterior boundary
    {
        FractalConfig cfg;
        cfg.width = fullBench ? 192 : 96;
        cfg.height = fullBench ? 144 : 72;
        cfg.SetCenter(
            BigFloat("-1.99999999655308045362110874015473483139206276235932946992201526"),
            BigFloat(0.0));
        cfg.zoom = 1.5e17;
        cfg.maxIterations = 16000;
        runBench("PerturbLdsBla_1.5e17_Minibrot", cfg);
    }

    // 2. Seahorse Valley deep minibrot edge (zoom = 5e23, maxIter = 18000) — high-period interior + 14k filaments
    {
        FractalConfig cfg;
        cfg.width = fullBench ? 160 : 80;
        cfg.height = fullBench ? 120 : 60;
        cfg.SetCenter(
            BigFloat("-0.743643887037158704752191506114774"),
            BigFloat("0.131825904205311970493132056385139"));
        cfg.zoom = 5e23;
        cfg.maxIterations = 18000;
        runBench("Seahorse_5e23_Minibrot", cfg);
    }

    // 3. PerturbLdsBla escaping filament spread (zoom = 2.5e15, maxIter = 16000)
    {
        FractalConfig cfg;
        cfg.width = fullBench ? 192 : 96;
        cfg.height = fullBench ? 144 : 72;
        cfg.SetCenter(
            BigFloat("-1.7497591451303665161306330584152263895062626668"),
            BigFloat("0.0000000036851379492923185000018595062626668"));
        cfg.zoom = 2.5e15;
        cfg.maxIterations = 16000;
        runBench("PerturbLdsBla_2.5e15_FilamentSpread", cfg);
    }

    // 4. PerturbDeepExp ultra-deep period-40 minibrot (zoom = 1.5e46, maxIter = 12000) — FloatExp interior/exterior boundary
    {
        FractalConfig cfg;
        cfg.width = fullBench ? 160 : 80;
        cfg.height = fullBench ? 120 : 60;
        cfg.SetCenter(
            BigFloat("-1.99999999999999999999998775408187877626974572395292894510228233"),
            BigFloat(0.0));
        cfg.zoom = 1.5e46;
        cfg.maxIterations = 12000;
        runBench("PerturbDeepExp_1.5e46_Minibrot", cfg);
    }
}

TEST_CASE(Gpu, SinglePassSkipRectMatchesFullKeyframeAndMultiBand)
{
    std::atomic<bool> cancel{};
    FractalEngine gpu(ExecutionMode::Gpu, true);
    ASSERT_TRUE(gpu.IsGpuAvailable());

    auto verifyScene = [&](FractalType type, const BigFloat& cx, const BigFloat& cy, double baseZoom, int maxIter)
    {
        MoviePlan p;
        p.width = 96;
        p.height = 72;
        p.fps = 30;
        p.seconds = 4;
        p.motionSmoothing = false;
        p.useGpu = true;
        p.start.fractalType = type;
        p.start.width = p.width;
        p.start.height = p.height;
        p.start.SetCenter(cx, cy);
        p.start.zoom = baseZoom;
        p.start.maxIterations = maxIter;
        p.targetX = cx;
        p.targetY = cy;
        p.endZoom = baseZoom * 16.0;

        const auto pyramid = PlanZoomKeyframes(p);
        ASSERT_TRUE(pyramid.enabled);
        ASSERT_GE(pyramid.keyframes.size(), 2u);

        const auto& outerKf = pyramid.keyframes[0].camera;
        const auto& innerKf = pyramid.keyframes[1].camera;
        const auto innerRect = ComputeInnerSkipRect(outerKf, innerKf);
        ASSERT_TRUE(innerRect.valid);

        // Disable keyframe subpixel budget here to isolate single-pass skipRect exactness.
        gpu.SetGpuKeyframeSubpixelBudgetEnabled(false);
        gpu.SetGpuSinglePassSkipRectEnabled(true);

        const auto fullOuter = RenderMovieKeyframe(p, outerKf, nullptr, cancel, {}, outerKf.height, &gpu);
        const auto innerPixels = RenderMovieKeyframe(p, innerKf, nullptr, cancel, {}, innerKf.height, &gpu);

        // Render outer keyframe in multiple horizontal bands (bandRows = 24) so band boundaries
        // cut right through innerRect.y0 and innerRect.y1, exercising band-local halo clamping.
        float lastProgress = -1.0f;
        int progressCalls = 0;
        auto singlePassOuter = RenderMovieKeyframe(
            p, outerKf, &innerRect, cancel,
            [&](float prog)
            {
                ASSERT_GE(prog, lastProgress - 1e-5f);
                ASSERT_LE(prog, 1.0001f);
                lastProgress = prog;
                ++progressCalls;
            },
            24, &gpu);

        ASSERT_GT(progressCalls, 1);
        ASSERT_NEAR(1.0f, lastProgress, 1e-3f);
        ASSERT_EQ(fullOuter.size(), singlePassOuter.size());

        // Inside skipRect, CSResolveAndBlend must write deterministic 0u; outside skipRect,
        // every pixel has an identical 3x3 primary neighborhood and must match fullOuter tightly.
        double outerMaxDiff = 0.0;
        for (int y = 0; y < outerKf.height; ++y)
        {
            for (int x = 0; x < outerKf.width; ++x)
            {
                const size_t i = static_cast<size_t>(y) * static_cast<size_t>(outerKf.width) + static_cast<size_t>(x);
                if (x >= innerRect.x0 && x < innerRect.x1 &&
                    y >= innerRect.y0 && y < innerRect.y1)
                {
                    ASSERT_EQ(0u, singlePassOuter[i]);
                    continue;
                }
                for (int shift : { 0, 8, 16 })
                {
                    outerMaxDiff = std::max(outerMaxDiff,
                        std::abs(static_cast<double>((fullOuter[i] >> shift) & 255) -
                                 static_cast<double>((singlePassOuter[i] >> shift) & 255)));
                }
            }
        }
        ASSERT_LE(outerMaxDiff, 1.0);

        CompositeInnerKeyframe(singlePassOuter, outerKf, innerPixels, innerKf, innerRect, cancel);
        ASSERT_LT(FilteredPixelError(fullOuter, singlePassOuter, outerKf.width, outerKf.height), 4.5);
    };

    // 1. Shallow FP32 shader
    verifyScene(FractalType::Mandelbrot, BigFloat(-0.7436438870371587), BigFloat(0.1318259042053119), 2.0, 250);
    // 2. PerturbLds (BurningShip, no BLA)
    verifyScene(FractalType::BurningShip, BigFloat(-1.755), BigFloat(-0.025), 200.0, 400);
    // 3. PerturbLdsBla multi-pass (maxIter > 2048)
    verifyScene(
        FractalType::Mandelbrot,
        BigFloat("-1.99999999655308045362110874015473483139206276235932946992201526"),
        BigFloat(0.0),
        1.5e17,
        4500);
    // 4. kGpuDeepExpThreshold-straddling zoom (5e21): 4-strip Left/Right strips would inflate above 1e22,
    //    whereas single-pass skipRect stays at full keyframe zoom in PerturbLdsBla.
    verifyScene(
        FractalType::Mandelbrot,
        BigFloat("-0.743643887037158704752191506114774"),
        BigFloat("0.131825904205311970493132056385139"),
        5e21,
        4500);
    // 5. PerturbDeepExp multi-pass (zoom = 1.5e46, maxIter > 2048)
    verifyScene(
        FractalType::Mandelbrot,
        BigFloat("-1.99999999999999999999998775408187877626974572395292894510228233"),
        BigFloat(0.0),
        1.5e46,
        4500);

    // 6. Border-touching skipRect (x0 == 0, y0 == 0) and defensive RenderGpuMovieBand primary clamping
    {
        MoviePlan p;
        p.width = 64;
        p.height = 48;
        p.fps = 24;
        p.seconds = 1;
        p.motionSmoothing = false;
        p.useGpu = true;
        p.start.width = p.width;
        p.start.height = p.height;
        p.start.SetCenter(BigFloat(-0.7436438870371587), BigFloat(0.1318259042053119));
        p.start.zoom = 2.0;
        p.start.maxIterations = 250;
        p.targetX = p.start.hpCenterX;
        p.targetY = p.start.hpCenterY;
        p.endZoom = 2.0;

        gpu.SetGpuKeyframeSubpixelBudgetEnabled(false);
        gpu.SetGpuSinglePassSkipRectEnabled(true);
        const auto fullKf = RenderMovieKeyframe(p, p.start, nullptr, cancel, {}, p.height, &gpu);

        KeyframeInnerRect borderRect{};
        borderRect.valid = true;
        borderRect.x0 = 0;
        borderRect.y0 = 0;
        borderRect.x1 = p.width / 2;
        borderRect.y1 = p.height / 2;
        const auto borderKf = RenderMovieKeyframe(p, p.start, &borderRect, cancel, {}, 16, &gpu);
        ASSERT_EQ(fullKf.size(), borderKf.size());
        double borderMaxDiff = 0.0;
        for (int y = 0; y < p.height; ++y)
        {
            for (int x = 0; x < p.width; ++x)
            {
                const size_t i = static_cast<size_t>(y) * static_cast<size_t>(p.width) + static_cast<size_t>(x);
                if (x < borderRect.x1 && y < borderRect.y1)
                {
                    ASSERT_EQ(0u, borderKf[i]);
                }
                else
                {
                    for (int shift : { 0, 8, 16 })
                    {
                        borderMaxDiff = std::max(borderMaxDiff,
                            std::abs(static_cast<double>((fullKf[i] >> shift) & 255) -
                                     static_cast<double>((borderKf[i] >> shift) & 255)));
                    }
                }
            }
        }
        ASSERT_LE(borderMaxDiff, 1.0);

        // Direct RenderGpuMovieBand: un-inset primary (primary == visible) must be clamped inward by 1 px,
        // and empty visible with valid primary must skip nothing.
        auto renderDirectBand = [&](const GpuBandSkipRect* skip) -> std::vector<uint32_t>
        {
            std::vector<uint32_t> out(static_cast<size_t>(p.width) * static_cast<size_t>(p.height), 0xDEADBEEFu);
            ASSERT_TRUE(gpu.BeginGpuMovieFrame(p.width, p.height, false));
            ASSERT_TRUE(gpu.RenderGpuMovieBand(
                p.start, 0, p.height, 0,
                p.palette.theme, p.palette.frequency, p.palette.phaseOffset, p.palette.invert, p.palette.interiorColor,
                out.data(), &cancel, false, skip));
            ASSERT_TRUE(gpu.FinishGpuMovieFrame(p.width, p.height, out.data(), nullptr));
            return out;
        };

        GpuBandSkipRect unInset{};
        unInset.visible = { 16, 12, 48, 36 };
        unInset.primary = unInset.visible; // Intentionally missing 1-px inset
        const auto clampedOut = renderDirectBand(&unInset);
        for (int y = 0; y < p.height; ++y)
        {
            for (int x = 0; x < p.width; ++x)
            {
                const size_t i = static_cast<size_t>(y) * static_cast<size_t>(p.width) + static_cast<size_t>(x);
                if (x >= 16 && x < 48 && y >= 12 && y < 36)
                {
                    ASSERT_EQ(0u, clampedOut[i]);
                }
                else
                {
                    ASSERT_EQ(fullKf[i], clampedOut[i]);
                }
            }
        }

        GpuBandSkipRect emptyVis{};
        emptyVis.primary = { 16, 12, 48, 36 }; // Must be ignored because visible is empty
        const auto fullFromEmptyVis = renderDirectBand(&emptyVis);
        ASSERT_TRUE(fullKf == fullFromEmptyVis);
    }

    gpu.SetGpuKeyframeSubpixelBudgetEnabled(true);
}

TEST_CASE(Gpu, KeyframeSubpixelBudgetPreservesResampledQuality)
{
    std::atomic<bool> cancel{};
    FractalEngine gpu(ExecutionMode::Gpu, true);
    ASSERT_TRUE(gpu.IsGpuAvailable());

    auto verifyBudget = [&](const BigFloat& cx, const BigFloat& cy, double baseZoom, int maxIter, float frequency, bool smooth)
    {
        MoviePlan p;
        p.width = 128;
        p.height = 96;
        p.fps = 30;
        p.seconds = 4;
        p.palette.frequency = frequency;
        p.motionSmoothing = false;
        p.useGpu = true;
        p.start.width = p.width;
        p.start.height = p.height;
        p.start.SetCenter(cx, cy);
        p.start.zoom = baseZoom;
        p.start.maxIterations = maxIter;
        p.start.smooth = smooth;
        p.targetX = cx;
        p.targetY = cy;
        p.endZoom = baseZoom * 16.0;

        const auto pyramid = PlanZoomKeyframes(p);
        ASSERT_TRUE(pyramid.enabled);
        ASSERT_GE(pyramid.keyframes.size(), 2u);
        const auto& kf = pyramid.keyframes[0].camera;

        gpu.SetGpuKeyframeSubpixelBudgetEnabled(false);
        const auto kfFull = RenderMovieKeyframe(p, kf, nullptr, cancel, {}, kf.height, &gpu);
        gpu.SetGpuKeyframeSubpixelBudgetEnabled(true);
        const auto kfSmart = RenderMovieKeyframe(p, kf, nullptr, cancel, {}, kf.height, &gpu);
        ASSERT_EQ(kfFull.size(), kfSmart.size());

        // Compare resampled 1x frames across the keyframe's full rho range: anchor (1.5x),
        // mid-range (~1.22x), and lastFrame (~1.0x, matching the deepest keyframe's center).
        const uint32_t sampleFrames[3]{
            pyramid.keyframes[0].firstFrame,
            (pyramid.keyframes[0].firstFrame + pyramid.keyframes[0].lastFrame) / 2,
            pyramid.keyframes[0].lastFrame
        };
        for (uint32_t frameIdx : sampleFrames)
        {
            const auto cam = p.CameraAt(static_cast<double>(frameIdx));
            std::vector<uint32_t> resampledFull, resampledSmart;
            ResampleKeyframeFrame(kfFull, kf, nullptr, nullptr, 0.0f, cam, nullptr, resampledFull, cancel);
            ResampleKeyframeFrame(kfSmart, kf, nullptr, nullptr, 0.0f, cam, nullptr, resampledSmart, cancel);
            ASSERT_EQ(resampledFull.size(), resampledSmart.size());
            ASSERT_LT(FilteredPixelError(resampledFull, resampledSmart, p.width, p.height), 2.5);

            const auto direct1x = RenderMovieFrame(p, static_cast<double>(frameIdx), cancel, {}, p.height, &gpu);
            const double errFullVsDirect = FilteredPixelError(direct1x, resampledFull, p.width, p.height);
            const double errSmartVsDirect = FilteredPixelError(direct1x, resampledSmart, p.width, p.height);
            ASSERT_LE(errSmartVsDirect, errFullVsDirect + 1.5);
            ASSERT_LT(errSmartVsDirect, (frequency > 1.5f) ? 10.0 : 7.0);
        }

        // Direct 1x RenderMovieFrame must remain completely unaffected by the keyframe budget toggle.
        gpu.SetGpuKeyframeSubpixelBudgetEnabled(false);
        const auto directOff = RenderMovieFrame(p, 0.0, cancel, {}, p.height, &gpu);
        gpu.SetGpuKeyframeSubpixelBudgetEnabled(true);
        const auto directOn = RenderMovieFrame(p, 0.0, cancel, {}, p.height, &gpu);
        ASSERT_TRUE(directOff == directOn);
    };

    const BigFloat p16X("-1.99999999655308045362110874015473483139206276235932946992201526");
    const BigFloat p16Y(0.0);

    // 1. Standard palette frequency at deep PerturbLdsBla minibrot
    verifyBudget(p16X, p16Y, 1.5e17, 4500, 1.0f, true);
    // 2. High palette frequency (4x) verifies frequency-scaled threshold prevents gradient aliasing
    verifyBudget(p16X, p16Y, 1.5e17, 4500, 4.0f, true);
    // 3. Non-smooth (banded) coloring verifies hard iteration steps stay at full 4x subpixels
    verifyBudget(BigFloat(-0.7436438870371587), BigFloat(0.1318259042053119), 2.0, 250, 1.0f, false);
}

TEST_CASE(Gpu, BenchmarkKeyframeOptimizationsDeepZoom)
{
    std::atomic<bool> cancel{};
    FractalEngine gpu(ExecutionMode::Gpu, true);
    ASSERT_TRUE(gpu.IsGpuAvailable());

    bool fullBench = false;
#if defined(_WIN32)
    char* envVal = nullptr;
    size_t envLen = 0;
    if (_dupenv_s(&envVal, &envLen, "FRACTAL_RUN_GPU_BENCH") == 0 && envVal)
    {
        fullBench = (envVal[0] == '1');
        std::free(envVal);
    }
#endif
    constexpr int trials = 3;

    auto medianOf = [](std::vector<double> vals) -> double
    {
        std::sort(vals.begin(), vals.end());
        return vals[vals.size() / 2];
    };

    auto runBench = [&](const char* label, const BigFloat& cx, const BigFloat& cy, double baseZoom, int maxIter)
    {
        MoviePlan p;
        p.width = fullBench ? 160 : 96;
        p.height = fullBench ? 120 : 72;
        p.fps = 30;
        p.seconds = 4;
        p.motionSmoothing = false;
        p.useGpu = true;
        p.start.width = p.width;
        p.start.height = p.height;
        p.start.SetCenter(cx, cy);
        p.start.zoom = baseZoom;
        p.start.maxIterations = maxIter;
        p.targetX = cx;
        p.targetY = cy;
        p.endZoom = baseZoom * 16.0;

        const auto pyramid = PlanZoomKeyframes(p);
        ASSERT_TRUE(pyramid.enabled);
        ASSERT_GE(pyramid.keyframes.size(), 2u);
        const auto& outerKf = pyramid.keyframes[0].camera;
        const auto& innerKf = pyramid.keyframes[1].camera;
        const auto innerRect = ComputeInnerSkipRect(outerKf, innerKf);
        ASSERT_TRUE(innerRect.valid);

        // Pre-render inner keyframe for visual equivalence check and warm up GPU shaders.
        gpu.SetGpuSinglePassSkipRectEnabled(true);
        gpu.SetGpuKeyframeSubpixelBudgetEnabled(true);
        const auto innerPixels = RenderMovieKeyframe(p, innerKf, nullptr, cancel, {}, innerKf.height, &gpu);
        gpu.PrepareDeepReference(outerKf, &cancel);

        auto renderMode = [&](bool singlePass, bool smartBudget, std::vector<uint32_t>* outPixels) -> double
        {
            gpu.SetGpuSinglePassSkipRectEnabled(singlePass);
            gpu.SetGpuKeyframeSubpixelBudgetEnabled(smartBudget);
            const auto t0 = std::chrono::steady_clock::now();
            auto px = RenderMovieKeyframe(p, outerKf, &innerRect, cancel, {}, outerKf.height, &gpu);
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            ASSERT_EQ(static_cast<size_t>(outerKf.width) * static_cast<size_t>(outerKf.height), px.size());
            if (outPixels) *outPixels = std::move(px);
            return ms;
        };

        // Warm up all 3 configurations and verify resampled 1x visual quality.
        std::vector<uint32_t> baseKf, spOnlyKf, optKf;
        renderMode(false, false, &baseKf);
        renderMode(true, false, &spOnlyKf);
        renderMode(true, true, &optKf);

        CompositeInnerKeyframe(baseKf, outerKf, innerPixels, innerKf, innerRect, cancel);
        CompositeInnerKeyframe(spOnlyKf, outerKf, innerPixels, innerKf, innerRect, cancel);
        CompositeInnerKeyframe(optKf, outerKf, innerPixels, innerKf, innerRect, cancel);
        std::vector<uint32_t> base1x, spOnly1x, opt1x;
        const auto cam0 = p.CameraAt(static_cast<double>(pyramid.keyframes[0].firstFrame));
        ResampleKeyframeFrame(baseKf, outerKf, nullptr, nullptr, 0.0f, cam0, nullptr, base1x, cancel);
        ResampleKeyframeFrame(spOnlyKf, outerKf, nullptr, nullptr, 0.0f, cam0, nullptr, spOnly1x, cancel);
        ResampleKeyframeFrame(optKf, outerKf, nullptr, nullptr, 0.0f, cam0, nullptr, opt1x, cancel);
        ASSERT_LT(FilteredPixelError(base1x, spOnly1x, p.width, p.height), 2.5);
        const double err1x = FilteredPixelError(base1x, opt1x, p.width, p.height);
        ASSERT_LT(err1x, 2.5);
        if (!fullBench)
        {
            gpu.SetGpuSinglePassSkipRectEnabled(true);
            gpu.SetGpuKeyframeSubpixelBudgetEnabled(true);
            return;
        }

        std::vector<double> baseTimes, spOnlyTimes, optTimes;
        for (int t = 0; t < trials; ++t)
        {
            if ((t & 1) == 0)
            {
                baseTimes.push_back(renderMode(false, false, nullptr));
                spOnlyTimes.push_back(renderMode(true, false, nullptr));
                optTimes.push_back(renderMode(true, true, nullptr));
            }
            else
            {
                optTimes.push_back(renderMode(true, true, nullptr));
                spOnlyTimes.push_back(renderMode(true, false, nullptr));
                baseTimes.push_back(renderMode(false, false, nullptr));
            }
        }
        gpu.SetGpuSinglePassSkipRectEnabled(true);
        gpu.SetGpuKeyframeSubpixelBudgetEnabled(true);

        const double medBase = medianOf(baseTimes);
        const double medSpOnly = medianOf(spOnlyTimes);
        const double medOpt = medianOf(optTimes);

        std::cout << "  [KF-BENCH] " << label
                  << " | kf=" << outerKf.width << "x" << outerKf.height
                  << " skip=" << (innerRect.x1 - innerRect.x0) << "x" << (innerRect.y1 - innerRect.y0)
                  << " maxIter=" << maxIter
                  << " | 4strip+full=" << std::fixed << std::setprecision(1) << medBase << "ms"
                  << " | 1pass+full=" << medSpOnly << "ms (" << std::setprecision(2) << (medBase / std::max(0.01, medSpOnly)) << "x)"
                  << " | 1pass+smartSub=" << std::setprecision(1) << medOpt << "ms (" << std::setprecision(2) << (medBase / std::max(0.01, medOpt)) << "x)"
                  << " | 1xErr=" << std::setprecision(2) << err1x << "\n";
    };

    runBench(
        "Seahorse_5e23_Minibrot",
        BigFloat("-0.743643887037158704752191506114774"),
        BigFloat("0.131825904205311970493132056385139"),
        5e23,
        18000);

    runBench(
        "Boundary_5e21_DeepExpStraddle",
        BigFloat("-0.743643887037158704752191506114774"),
        BigFloat("0.131825904205311970493132056385139"),
        5e21,
        12000);

    runBench(
        "PerturbDeepExp_1.5e46_Minibrot",
        BigFloat("-1.99999999999999999999998775408187877626974572395292894510228233"),
        BigFloat(0.0),
        1.5e46,
        12000);
}

TEST_CASE(Gpu, BenchmarkFullFrameAccum4KKeyframe)
{
    std::atomic<bool> cancel{};
    FractalEngine gpu(ExecutionMode::Gpu, true);
    ASSERT_TRUE(gpu.IsGpuAvailable());
    ASSERT_EQ(32ULL * 1024 * 1024, gpu.GetGpuFullFrameAccumMaxPixels());

    bool fullBench = false;
#if defined(_WIN32)
    char* envVal = nullptr;
    size_t envLen = 0;
    if (_dupenv_s(&envVal, &envLen, "FRACTAL_RUN_GPU_BENCH") == 0 && envVal)
    {
        fullBench = (envVal[0] == '1');
        std::free(envVal);
    }
#endif
    constexpr int trials = 5;

    auto medianOf = [](std::vector<double> vals) -> double
    {
        std::sort(vals.begin(), vals.end());
        return vals[vals.size() / 2];
    };

    MoviePlan p;
    p.width = 3840;
    p.height = 2160;
    p.fps = 30;
    p.seconds = 4;
    p.motionSmoothing = false;
    p.useGpu = true;
    p.start.width = p.width;
    p.start.height = p.height;
    p.start.SetCenter(BigFloat(-0.7436438870371587), BigFloat(0.1318259042053119));
    p.start.zoom = 2.0;
    p.start.maxIterations = 64;
    p.targetX = p.start.hpCenterX;
    p.targetY = p.start.hpCenterY;
    p.endZoom = 32.0;

    const auto pyramid = PlanZoomKeyframes(p);
    ASSERT_TRUE(pyramid.enabled);
    ASSERT_GE(pyramid.keyframes.size(), 2u);
    const auto& outerKf = pyramid.keyframes[0].camera;
    const auto& innerKf = pyramid.keyframes[1].camera;
    ASSERT_EQ(5772, outerKf.width);
    ASSERT_EQ(3252, outerKf.height);
    const size_t kfPixels = static_cast<size_t>(outerKf.width) * static_cast<size_t>(outerKf.height);
    ASSERT_GT(kfPixels, 16ULL * 1024 * 1024);
    ASSERT_LE(kfPixels, 32ULL * 1024 * 1024);

    const auto innerRect = ComputeInnerSkipRect(outerKf, innerKf);
    ASSERT_TRUE(innerRect.valid);

    // Match MovieExport.cpp's GPU keyframe band budget (3840*1080 / 5772 = 718 rows -> 5 bands)
    const int prodBandRows = std::clamp((3840 * 1080) / outerKf.width, 64, outerKf.height);

    auto runBench = [&](const char* label, const KeyframeInnerRect* skipRect, int bandRows)
    {
        const int expectedBands = (outerKf.height + bandRows - 1) / bandRows;
        auto renderMode = [&](bool fullAccum32M, std::vector<uint32_t>* outPixels) -> double
        {
            gpu.SetGpuFullFrameAccumMaxPixels(fullAccum32M ? 0 : (16ULL * 1024 * 1024));
            const auto t0 = std::chrono::steady_clock::now();
            auto px = RenderMovieKeyframe(p, outerKf, skipRect, cancel, {}, bandRows, &gpu);
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            ASSERT_EQ(kfPixels, px.size());
            ASSERT_EQ(fullAccum32M, gpu.LastGpuMovieFrameUsedFullAccum());
            if (outPixels) *outPixels = std::move(px);
            return ms;
        };

        // Warm up both paths (allocates full-frame accum & staging buffers once) and verify
        // bit-exact equivalence between 16M strip readback and 32M GPU-resident accumulation.
        std::vector<uint32_t> stripPx, fullPx;
        renderMode(false, &stripPx);
        renderMode(true, &fullPx);
        ASSERT_TRUE(stripPx == fullPx);
        stripPx.clear();
        stripPx.shrink_to_fit();
        fullPx.clear();
        fullPx.shrink_to_fit();
        if (!fullBench)
        {
            gpu.SetGpuFullFrameAccumMaxPixels(0);
            return;
        }

        std::vector<double> stripTimes, fullTimes;
        stripTimes.reserve(static_cast<size_t>(trials));
        fullTimes.reserve(static_cast<size_t>(trials));
        for (int t = 0; t < trials; ++t)
        {
            if ((t & 1) == 0)
            {
                stripTimes.push_back(renderMode(false, nullptr));
                fullTimes.push_back(renderMode(true, nullptr));
            }
            else
            {
                fullTimes.push_back(renderMode(true, nullptr));
                stripTimes.push_back(renderMode(false, nullptr));
            }
        }
        gpu.SetGpuFullFrameAccumMaxPixels(0);

        const double medStrip = medianOf(stripTimes);
        const double medFull = medianOf(fullTimes);
        const double speedup = medStrip / std::max(0.01, medFull);

        std::cout << "  [ACCUM-BENCH] " << label
                  << " | kf=" << outerKf.width << "x" << outerKf.height
                  << " (" << std::fixed << std::setprecision(1) << (static_cast<double>(kfPixels) / 1e6) << "M px)"
                  << " bands=" << expectedBands
                  << " | 16M-strip=" << medStrip << "ms"
                  << " | 32M-full=" << medFull << "ms"
                  << " (" << std::setprecision(2) << speedup << "x)\n";
    };

    // 1. 4K 1.5x outer keyframe with single-pass skipRect at production band budget (718 rows -> 5 bands)
    runBench("4K_1.5x_OuterKf_5band", &innerRect, prodBandRows);

    // 2. 4K 1.5x full keyframe at deep-zoom TDR band size (~204 rows -> 16 bands)
    runBench("4K_1.5x_FullKf_16band", nullptr, 204);
}

TEST_CASE(Gpu, DirectionalLightingMatchesCpuAcrossBandsNewtonAndSkipRect)
{
    std::atomic<bool> cancel{};
    FractalEngine gpu(ExecutionMode::Gpu, true);
    FractalEngine cpu(ExecutionMode::Automatic);
    ASSERT_TRUE(gpu.IsGpuAvailable());

    auto verifyLitMovie = [&](MoviePlan gpuPlan, double frame)
    {
        MoviePlan cpuPlan = gpuPlan;
        cpuPlan.useGpu = false;

        MoviePlan unlitPlan = gpuPlan;
        unlitPlan.palette.lighting.enabled = false;

        const auto gpuWhole = RenderMovieFrame(gpuPlan, frame, cancel, {}, gpuPlan.height, &gpu);
        const auto gpuBanded = RenderMovieFrame(gpuPlan, frame, cancel, {}, 7, &gpu);
        const auto cpuWhole = RenderMovieFrame(cpuPlan, frame, cancel, {}, cpuPlan.height, &cpu);
        const auto gpuUnlit = RenderMovieFrame(unlitPlan, frame, cancel, {}, unlitPlan.height, &gpu);

        ASSERT_EQ(static_cast<size_t>(gpuPlan.width) * static_cast<size_t>(gpuPlan.height), gpuWhole.size());
        ASSERT_EQ(gpuWhole.size(), gpuBanded.size());
        ASSERT_FALSE(gpuWhole == gpuUnlit);

        // Halo rows must guarantee zero band seams with 3x3 Sobel 3D lighting.
        for (size_t i = 0; i < gpuWhole.size(); ++i)
        {
            for (int shift : { 0, 8, 16 })
            {
                ASSERT_NEAR((gpuWhole[i] >> shift) & 255, (gpuBanded[i] >> shift) & 255, 1);
            }
        }

        const double err = FilteredPixelError(cpuWhole, gpuWhole, gpuPlan.width, gpuPlan.height);
        ASSERT_LT(err, 4.5);
    };

    // 1. Mandelbrot deep perturbation + motion smoothing + 3D directional lighting
    {
        MoviePlan p;
        p.width = 97;
        p.height = 65;
        p.fps = 24;
        p.seconds = 1;
        p.motionSmoothing = true;
        p.useGpu = true;
        p.palette.theme = ColorTheme(PresetTheme::Inferno);
        p.start.SetCenter(
            BigFloat("-0.743643887037158704752191506114774"),
            BigFloat("0.131825904205311970493132056385139"));
        p.targetX = p.start.hpCenterX;
        p.targetY = p.start.hpCenterY;
        p.start.zoom = 50.0;
        p.endZoom = 5e5;
        p.start.maxIterations = 600;
        p.palette.lighting.enabled = true;
        p.palette.lighting.azimuthDeg = 135.0f;
        p.palette.lighting.elevationDeg = 40.0f;
        p.palette.lighting.strength = 1.4f;
        verifyLitMovie(p, 12.0);
    }

    // 2. Newton multi-basin fractal + 3D directional lighting
    {
        MoviePlan p;
        p.width = 96;
        p.height = 64;
        p.fps = 24;
        p.seconds = 1;
        p.motionSmoothing = false;
        p.useGpu = true;
        p.palette.theme = ColorTheme(PresetTheme::TwilightOcean);
        p.start.fractalType = FractalType::Newton;
        p.start.SetCenter(0.0, 0.0);
        p.targetX = BigFloat(0.0);
        p.targetY = BigFloat(0.0);
        p.start.zoom = 1.0;
        p.endZoom = 6.0;
        p.start.maxIterations = 256;
        p.palette.lighting.enabled = true;
        p.palette.lighting.azimuthDeg = 225.0f;
        p.palette.lighting.elevationDeg = 35.0f;
        p.palette.lighting.strength = 1.2f;
        verifyLitMovie(p, 8.0);
    }

    // 3. Single-pass skipRect keyframe with 3D directional lighting matches full keyframe outside skipRect
    {
        MoviePlan p;
        p.width = 96;
        p.height = 72;
        p.fps = 30;
        p.seconds = 4;
        p.motionSmoothing = false;
        p.useGpu = true;
        p.start.width = p.width;
        p.start.height = p.height;
        p.start.SetCenter(BigFloat(-0.7436438870371587), BigFloat(0.1318259042053119));
        p.start.zoom = 2.0;
        p.start.maxIterations = 250;
        p.targetX = p.start.hpCenterX;
        p.targetY = p.start.hpCenterY;
        p.endZoom = 32.0;
        p.palette.lighting.enabled = true;
        p.palette.lighting.azimuthDeg = 135.0f;
        p.palette.lighting.elevationDeg = 45.0f;
        p.palette.lighting.strength = 1.3f;

        const auto pyramid = PlanZoomKeyframes(p);
        ASSERT_TRUE(pyramid.enabled);
        ASSERT_GE(pyramid.keyframes.size(), 2u);
        const auto& outerKf = pyramid.keyframes[0].camera;
        const auto& innerKf = pyramid.keyframes[1].camera;
        const auto innerRect = ComputeInnerSkipRect(outerKf, innerKf);
        ASSERT_TRUE(innerRect.valid);

        gpu.SetGpuKeyframeSubpixelBudgetEnabled(false);
        gpu.SetGpuSinglePassSkipRectEnabled(true);
        const auto fullKf = RenderMovieKeyframe(p, outerKf, nullptr, cancel, {}, outerKf.height, &gpu);
        const auto skipKf = RenderMovieKeyframe(p, outerKf, &innerRect, cancel, {}, 24, &gpu);
        gpu.SetGpuKeyframeSubpixelBudgetEnabled(true);

        ASSERT_EQ(fullKf.size(), skipKf.size());
        for (int y = 0; y < outerKf.height; ++y)
        {
            for (int x = 0; x < outerKf.width; ++x)
            {
                const size_t i = static_cast<size_t>(y) * static_cast<size_t>(outerKf.width) + static_cast<size_t>(x);
                if (x >= innerRect.x0 && x < innerRect.x1 && y >= innerRect.y0 && y < innerRect.y1)
                {
                    ASSERT_EQ(0u, skipKf[i]);
                }
                else
                {
                    for (int shift : { 0, 8, 16 })
                    {
                        ASSERT_NEAR((fullKf[i] >> shift) & 255, (skipKf[i] >> shift) & 255, 1);
                    }
                }
            }
        }
    }
}

TEST_CASE(Gpu, PaletteFlowMatchesCpuAndStaticPhase)
{
    std::atomic<bool> cancel{};
    FractalEngine gpu(ExecutionMode::Gpu, true);
    FractalEngine cpu(ExecutionMode::Automatic);
    ASSERT_TRUE(gpu.IsGpuAvailable());

    MoviePlan p;
    p.width = 96;
    p.height = 64;
    p.fps = 24;
    p.seconds = 2;
    p.motionSmoothing = false;
    p.useGpu = true;
    p.palette.theme = ColorTheme(PresetTheme::Psychedelic);
    p.start.SetCenter(-0.75, 0.12);
    p.targetX = p.start.hpCenterX;
    p.targetY = p.start.hpCenterY;
    p.start.zoom = 2.5;
    p.endZoom = 2.5;
    p.start.maxIterations = 256;
    p.palette.phaseOffset = 0.15f;
    p.cycleSpeed = 0.5f;

    MoviePlan staticAt12 = p;
    staticAt12.palette.phaseOffset = p.PhaseAt(12.0);
    staticAt12.cycleSpeed = 0.0f;

    MoviePlan cpuPlan = p;
    cpuPlan.useGpu = false;

    const auto gpuFrame0 = RenderMovieFrame(p, 0.0, cancel, {}, p.height, &gpu);
    const auto gpuFrame12 = RenderMovieFrame(p, 12.0, cancel, {}, p.height, &gpu);
    const auto gpuStatic12 = RenderMovieFrame(staticAt12, 12.0, cancel, {}, staticAt12.height, &gpu);
    const auto cpuFrame12 = RenderMovieFrame(cpuPlan, 12.0, cancel, {}, cpuPlan.height, &cpu);

    ASSERT_EQ(static_cast<size_t>(p.width) * static_cast<size_t>(p.height), gpuFrame12.size());
    ASSERT_FALSE(gpuFrame0 == gpuFrame12);
    ASSERT_TRUE(gpuFrame12 == gpuStatic12);
    ASSERT_LT(FilteredPixelError(cpuFrame12, gpuFrame12, p.width, p.height), 4.5);
}

TEST_CASE(Gpu, HistogramEqualizationMatchesCpuAndHasNoBandSeams)
{
    std::atomic<bool> cancel{};
    FractalEngine gpu(ExecutionMode::Gpu, true);
    FractalEngine cpu(ExecutionMode::Automatic);
    ASSERT_TRUE(gpu.IsGpuAvailable());

    auto verifyHistMovie = [&](MoviePlan plan, double frame)
    {
        MoviePlan gpuPlan = plan;
        gpuPlan.useGpu = true;
        MoviePlan cpuPlan = plan;
        cpuPlan.useGpu = false;
        MoviePlan stdPlan = gpuPlan;
        stdPlan.palette.histogramEqualize = false;

        // Histogram equalization disables the pre-colored keyframe zoom pyramid.
        ASSERT_FALSE(PlanZoomKeyframes(gpuPlan).enabled);

        const auto gpuWhole = RenderMovieFrame(gpuPlan, frame, cancel, {}, gpuPlan.height, &gpu);
        const auto gpuBanded = RenderMovieFrame(gpuPlan, frame, cancel, {}, 16, &gpu);
        const auto cpuWhole = RenderMovieFrame(cpuPlan, frame, cancel, {}, cpuPlan.height, &cpu);
        const auto gpuStd = RenderMovieFrame(stdPlan, frame, cancel, {}, stdPlan.height, &gpu);

        ASSERT_EQ(static_cast<size_t>(gpuPlan.width) * static_cast<size_t>(gpuPlan.height), gpuWhole.size());
        ASSERT_EQ(gpuWhole.size(), gpuBanded.size());
        ASSERT_FALSE(gpuWhole == gpuStd);

        // Shared frame-level probe CDF must guarantee zero seams across horizontal render bands.
        for (size_t i = 0; i < gpuWhole.size(); ++i)
        {
            for (int shift : { 0, 8, 16 })
            {
                ASSERT_NEAR((gpuWhole[i] >> shift) & 255, (gpuBanded[i] >> shift) & 255, 1);
            }
        }

        const double err = FilteredPixelError(cpuWhole, gpuWhole, gpuPlan.width, gpuPlan.height);
        ASSERT_LT(err, 4.5);
    };

    // 1. Mandelbrot deep zoom + histogram equalization + 3D lighting
    {
        MoviePlan p;
        p.width = 96;
        p.height = 64;
        p.fps = 30;
        p.seconds = 4;
        p.motionSmoothing = false;
        p.useGpu = true;
        p.palette.theme = ColorTheme(PresetTheme::Inferno);
        p.start.SetCenter(
            BigFloat("-0.743643887037158704752191506114774"),
            BigFloat("0.131825904205311970493132056385139"));
        p.targetX = p.start.hpCenterX;
        p.targetY = p.start.hpCenterY;
        p.start.zoom = 50.0;
        p.endZoom = 5e5;
        p.start.maxIterations = 600;
        p.palette.histogramEqualize = true;
        p.palette.lighting.enabled = true;
        p.palette.lighting.azimuthDeg = 135.0f;
        p.palette.lighting.elevationDeg = 40.0f;
        p.palette.lighting.strength = 1.2f;
        verifyHistMovie(p, 10.0);
    }

    // 2. Newton multi-basin fractal + histogram equalization
    {
        MoviePlan p;
        p.width = 96;
        p.height = 64;
        p.fps = 30;
        p.seconds = 4;
        p.motionSmoothing = false;
        p.useGpu = true;
        p.palette.theme = ColorTheme(PresetTheme::TwilightOcean);
        p.start.fractalType = FractalType::Newton;
        p.start.SetCenter(0.0, 0.0);
        p.targetX = BigFloat(0.0);
        p.targetY = BigFloat(0.0);
        p.start.zoom = 1.0;
        p.endZoom = 16.0;
        p.start.maxIterations = 256;
        p.palette.histogramEqualize = true;
        verifyHistMovie(p, 8.0);
    }
}

TEST_CASE(Gpu, OrbitTrapAndStripeAverageMatchCpuAcrossShallowPerturbAndFallback)
{
    std::atomic<bool> cancel{};
    FractalEngine gpu(ExecutionMode::Gpu, true);
    FractalEngine cpu(ExecutionMode::Automatic);
    ASSERT_TRUE(gpu.IsGpuAvailable());

    const std::array<ColoringMode, 5> orbitModes{
        ColoringMode::StripeAverage,
        ColoringMode::OrbitTrapPoint,
        ColoringMode::OrbitTrapCross,
        ColoringMode::OrbitTrapRing,
        ColoringMode::DistanceEstimate
    };

    auto verifyParity = [&](FractalConfig cfg)
    {
        for (ColoringMode mode : orbitModes)
        {
            cfg.coloringMode = mode;
            ASSERT_TRUE(gpu.CanUseGpu(cfg));

            MoviePlan gpuPlan;
            gpuPlan.width = cfg.width;
            gpuPlan.height = cfg.height;
            gpuPlan.fps = 24;
            gpuPlan.seconds = 1;
            gpuPlan.motionSmoothing = false;
            gpuPlan.useGpu = true;
            gpuPlan.palette.theme = ColorTheme(PresetTheme::Inferno);
            gpuPlan.start = cfg;
            gpuPlan.targetX = cfg.hpCenterX;
            gpuPlan.targetY = cfg.hpCenterY;
            gpuPlan.endZoom = cfg.zoom;

            MoviePlan cpuPlan = gpuPlan;
            cpuPlan.useGpu = false;

            const auto gpuPixels = RenderMovieFrame(gpuPlan, 0.0, cancel, {}, gpuPlan.height, &gpu);
            const auto cpuPixels = RenderMovieFrame(cpuPlan, 0.0, cancel, {}, cpuPlan.height, &cpu);
            ASSERT_EQ(static_cast<size_t>(cfg.width) * static_cast<size_t>(cfg.height), gpuPixels.size());
            ASSERT_LT(FilteredPixelError(cpuPixels, gpuPixels, cfg.width, cfg.height), 5.0);
        }
    };

    // 1. Shallow Mandelbrot (ShallowCommon.hlsli)
    {
        FractalConfig cfg;
        cfg.width = 96;
        cfg.height = 64;
        cfg.SetCenter(-0.75, 0.12);
        cfg.zoom = 2.0;
        cfg.maxIterations = 256;
        verifyParity(cfg);
    }

    // 2. Shallow Julia (ShallowCommon.hlsli)
    {
        FractalConfig cfg;
        cfg.width = 96;
        cfg.height = 64;
        cfg.juliaSet = true;
        cfg.juliaX = BigFloat(-0.75);
        cfg.juliaY = BigFloat(0.11);
        cfg.SetCenter(0.0, 0.0);
        cfg.zoom = 1.5;
        cfg.maxIterations = 256;
        verifyParity(cfg);
    }

    // 3. PerturbLds Mandelbrot (zoom >= 16, bypasses BLA)
    {
        FractalConfig cfg;
        cfg.width = 96;
        cfg.height = 64;
        cfg.SetCenter(-0.7436438870371587, 0.1318259042053119);
        cfg.zoom = 500.0;
        cfg.maxIterations = 400;
        verifyParity(cfg);
    }

    // 4. PerturbLds Burning Ship
    {
        FractalConfig cfg;
        cfg.fractalType = FractalType::BurningShip;
        cfg.width = 96;
        cfg.height = 64;
        cfg.SetCenter(-1.755, -0.025);
        cfg.zoom = 200.0;
        cfg.maxIterations = 350;
        verifyParity(cfg);
    }

    // 5. Ultra-deep zoom (>= kGpuDeepExpThreshold) falls back cleanly to CPU for non-EscapeTime modes.
    {
        FractalConfig ultra;
        ultra.width = 32;
        ultra.height = 24;
        ultra.SetCenter(
            BigFloat("-0.743643887037158704752191506114774"),
            BigFloat("0.131825904205311970493132056385139"));
        ultra.zoom = 1e35;
        ultra.maxIterations = 500;
        ultra.coloringMode = ColoringMode::OrbitTrapCross;
        ASSERT_FALSE(gpu.CanUseGpu(ultra));
        ultra.coloringMode = ColoringMode::DistanceEstimate;
        ASSERT_FALSE(gpu.CanUseGpu(ultra));
        ultra.coloringMode = ColoringMode::EscapeTime;
        ultra.interiorColoringMode = InteriorColoringMode::InteriorDistance;
        ASSERT_FALSE(gpu.CanUseGpu(ultra));
    }
}

TEST_CASE(Gpu, InteriorColoringAndDemLightingMatchCpuAcrossShallowPerturbAndInteractive)
{
    std::atomic<bool> cancel{};
    FractalEngine gpu(ExecutionMode::Gpu, true);
    FractalEngine cpu(ExecutionMode::Automatic);
    ASSERT_TRUE(gpu.IsGpuAvailable());

    const std::array<InteriorColoringMode, 3> interiorModes{
        InteriorColoringMode::AtomDomain,
        InteriorColoringMode::MinOrbit,
        InteriorColoringMode::InteriorDistance
    };

    auto verifyMovieParity = [&](FractalConfig cfg, bool enableLighting, double maxErr)
    {
        for (InteriorColoringMode imode : interiorModes)
        {
            cfg.interiorColoringMode = imode;
            ASSERT_TRUE(gpu.CanUseGpu(cfg));

            MoviePlan gpuPlan;
            gpuPlan.width = cfg.width;
            gpuPlan.height = cfg.height;
            gpuPlan.fps = 24;
            gpuPlan.seconds = 1;
            gpuPlan.motionSmoothing = false;
            gpuPlan.useGpu = true;
            gpuPlan.palette.theme = ColorTheme(PresetTheme::Inferno);
            gpuPlan.palette.lighting.enabled = enableLighting;
            gpuPlan.palette.lighting.azimuthDeg = 135.0f;
            gpuPlan.palette.lighting.elevationDeg = 40.0f;
            gpuPlan.palette.lighting.strength = 1.25f;
            gpuPlan.start = cfg;
            gpuPlan.targetX = cfg.hpCenterX;
            gpuPlan.targetY = cfg.hpCenterY;
            gpuPlan.endZoom = cfg.zoom;

            MoviePlan cpuPlan = gpuPlan;
            cpuPlan.useGpu = false;

            const auto gpuPixels = RenderMovieFrame(gpuPlan, 0.0, cancel, {}, gpuPlan.height, &gpu);
            const auto cpuPixels = RenderMovieFrame(cpuPlan, 0.0, cancel, {}, cpuPlan.height, &cpu);
            ASSERT_EQ(static_cast<size_t>(cfg.width) * static_cast<size_t>(cfg.height), gpuPixels.size());
            ASSERT_LT(FilteredPixelError(cpuPixels, gpuPixels, cfg.width, cfg.height), maxErr);
        }
    };

    // 1. Shallow Mandelbrot overview (main cardioid + period-2/3 bulbs) with DEM + 3D lighting.
    {
        FractalConfig cfg;
        cfg.width = 96;
        cfg.height = 64;
        cfg.SetCenter(-0.75, 0.0);
        cfg.zoom = 1.1;
        cfg.maxIterations = 256;
        cfg.coloringMode = ColoringMode::DistanceEstimate;
        verifyMovieParity(cfg, true, 6.0);
    }

    // 2. Shallow Julia (Basilica c = -1 and attracting c = -0.5 + 0.1i at maxIter = 400 to exercise negative dzExp)
    {
        FractalConfig cfg;
        cfg.width = 96;
        cfg.height = 64;
        cfg.juliaSet = true;
        cfg.juliaX = BigFloat(-1.0);
        cfg.juliaY = BigFloat(0.0);
        cfg.SetCenter(0.0, 0.0);
        cfg.zoom = 1.2;
        cfg.maxIterations = 256;
        cfg.coloringMode = ColoringMode::DistanceEstimate;
        verifyMovieParity(cfg, true, 6.0);

        cfg.juliaX = BigFloat(-0.5);
        cfg.juliaY = BigFloat(0.1);
        cfg.maxIterations = 400; // Past float32 |mu|^n underflow (~230 iters) without negative dzExp rescaling
        verifyMovieParity(cfg, true, 6.0);
    }

    // 3. PerturbLds Mandelbrot (zoom = 250 near period-2 neck & minibrots) with colored interior + 3D lighting.
    {
        FractalConfig cfg;
        cfg.width = 96;
        cfg.height = 64;
        cfg.SetCenter(-1.768, 0.0);
        cfg.zoom = 250.0;
        cfg.maxIterations = 350;
        cfg.coloringMode = ColoringMode::DistanceEstimate;
        verifyMovieParity(cfg, true, 6.0);
    }

    // 4. Interactive fused GPU frame (TryRenderInteractiveFrame) with DEM + InteriorDistance + 3D lighting.
    {
        FractalConfig cfg;
        cfg.width = 96;
        cfg.height = 64;
        cfg.SetCenter(-0.75, 0.0);
        cfg.zoom = 1.15;
        cfg.maxIterations = 256;
        cfg.coloringMode = ColoringMode::DistanceEstimate;
        cfg.interiorColoringMode = InteriorColoringMode::InteriorDistance;

        PaletteSettings pal{};
        pal.theme.SetPreset(PresetTheme::Cyberpunk);
        pal.lighting.enabled = true;
        pal.lighting.azimuthDeg = 120.0f;
        pal.lighting.elevationDeg = 38.0f;
        pal.lighting.strength = 1.2f;

        std::vector<float> cpuIters;
        std::vector<SubpixelSamples> cpuSubs;
        cpu.Compute(cfg, cpuIters, nullptr, &cpuSubs);
        std::vector<uint32_t> cpuPixels(cpuIters.size());
        pal.theme.Recolor(cpuIters, cpuPixels.data(), cpuPixels.size(), pal,
            RecolorContext{ cfg.fractalType, cfg.width, &cpuSubs, true });

        std::vector<uint32_t> gpuPixels;
        double elapsedMs = 0.0;
        ASSERT_TRUE(gpu.TryRenderInteractiveGpuFrame(
            cfg, pal.theme, pal.frequency, pal.phaseOffset, pal.invert, pal.interiorColor,
            &pal.lighting, pal.histogramEqualize, false,
            gpuPixels, nullptr, nullptr, elapsedMs));
        ASSERT_EQ(cpuPixels.size(), gpuPixels.size());
        ASSERT_LT(FilteredPixelError(cpuPixels, gpuPixels, cfg.width, cfg.height), 6.0);
    }
}

TEST_CASE(Gpu, InteractiveFusedGpuFrameMatchesCpuAcrossModesLightingAndHistogram)
{
    FractalEngine cpu(ExecutionMode::Automatic);
    FractalEngine gpu(ExecutionMode::Gpu, true);
    ASSERT_TRUE(gpu.IsGpuAvailable());

    // Verify pre-canceled shader precompilation returns immediately without error.
    std::atomic<bool> preCanceled{ true };
    FractalEngine::PrecompileGpuShaders(&preCanceled);

    ColorTheme theme(PresetTheme::Cyberpunk);
    DirectionalLightingParams noLight{};
    DirectionalLightingParams withLight{};
    withLight.enabled = true;
    withLight.azimuthDeg = 135.0f;
    withLight.elevationDeg = 45.0f;
    withLight.strength = 1.0f;

    auto verifyFused = [&](const FractalConfig& cfg, bool lighting, bool histogram, bool fastSub, double maxErr)
    {
        std::vector<float> cpuIters;
        std::vector<SubpixelSamples> cpuSubs;
        cpu.Compute(cfg, cpuIters, nullptr, &cpuSubs);

        const size_t total = static_cast<size_t>(cfg.width) * static_cast<size_t>(cfg.height);
        std::vector<uint32_t> cpuPixels(total);
        PaletteSettings cpuPal{};
        cpuPal.theme = theme;
        cpuPal.frequency = 1.1f;
        cpuPal.phaseOffset = 0.2f;
        cpuPal.invert = false;
        cpuPal.interiorColor = 0xFF000000;
        cpuPal.lighting = lighting ? withLight : noLight;
        cpuPal.histogramEqualize = histogram;
        theme.Recolor(
            cpuIters, cpuPixels.data(), total,
            cpuPal,
            RecolorContext{ cfg.fractalType, cfg.width, &cpuSubs, true });

        std::vector<uint32_t> gpuPixels;
        std::vector<float> gpuIters;
        double elapsedMs = 0.0;
        const bool ok = gpu.TryRenderInteractiveGpuFrame(
            cfg, theme, 1.1f, 0.2f, false, 0xFF000000,
            lighting ? &withLight : &noLight, histogram, fastSub,
            gpuPixels, &gpuIters, nullptr, elapsedMs);
        ASSERT_TRUE(ok);
        ASSERT_EQ(total, gpuPixels.size());
        ASSERT_EQ(total, gpuIters.size());
        ASSERT_GT(elapsedMs, 0.0);

        size_t iterSignMatches = 0;
        for (size_t i = 0; i < total; ++i)
        {
            ASSERT_TRUE(std::isfinite(gpuIters[i]));
            if ((cpuIters[i] < 0.0f) == (gpuIters[i] < 0.0f)) ++iterSignMatches;
        }
        ASSERT_GT(iterSignMatches, total * 95 / 100);

        const double err = FilteredPixelError(cpuPixels, gpuPixels, cfg.width, cfg.height);
        ASSERT_LT(err, maxErr);
    };

    // 1. Shallow Mandelbrot (standard + fastLiveSubpixels)
    {
        FractalConfig cfg;
        cfg.width = 96;
        cfg.height = 72;
        cfg.SetCenter(-0.75, 0.0);
        cfg.zoom = 1.5;
        cfg.maxIterations = 256;
        verifyFused(cfg, false, false, false, 4.5);
        verifyFused(cfg, false, false, true, 5.5);
    }

    // 2. Deep perturbation Mandelbrot with 3D lighting and histogram equalization
    {
        FractalConfig cfg;
        cfg.width = 96;
        cfg.height = 72;
        cfg.SetCenter(
            BigFloat("-0.743643887037158704752191506114774"),
            BigFloat("0.131825904205311970493132056385139"));
        cfg.zoom = 1e16;
        cfg.maxIterations = 1200;
        verifyFused(cfg, true, false, true, 6.0);
        verifyFused(cfg, false, true, false, 6.0);
    }

    // 3. Shallow Newton with fused GPU resolve
    {
        FractalConfig cfg;
        cfg.fractalType = FractalType::Newton;
        cfg.width = 80;
        cfg.height = 60;
        cfg.SetCenter(0.0, 0.0);
        cfg.zoom = 1.5;
        cfg.maxIterations = 100;
        verifyFused(cfg, false, false, true, 5.5);
    }

    // 4. Verify PrecompileGpuShaders restores the calling thread's OS priority on exit.
    {
        const int priorityBefore = GetThreadPriority(GetCurrentThread());
        std::atomic<bool> cancelWarmup{ false };
        std::thread canceler([&]()
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            cancelWarmup.store(true, std::memory_order_relaxed);
        });
        FractalEngine::PrecompileGpuShaders(&cancelWarmup);
        canceler.join();
        ASSERT_EQ(priorityBefore, GetThreadPriority(GetCurrentThread()));
    }
}

TEST_CASE(Gpu, AbortedMovieFrameDoesNotBlockInteractiveGpuRendering)
{
    FractalEngine gpu(ExecutionMode::Gpu, true);
    ASSERT_TRUE(gpu.IsGpuAvailable());

    FractalConfig cfg;
    cfg.width = 64;
    cfg.height = 48;
    cfg.SetCenter(-0.75, 0.0);
    cfg.zoom = 1.5;
    cfg.maxIterations = 128;

    ColorTheme theme(PresetTheme::ElectricBlue);
    std::vector<uint32_t> pixels;
    std::vector<float> iters;
    double elapsedMs = 0.0;

    // 1. ScopedGpuMovieFrame exiting without Finish() (simulating mid-frame cancel/failure)
    //    must clear movieFullFrameAccum so interactive GPU rendering succeeds immediately.
    {
        ScopedGpuMovieFrame guard(gpu, cfg.width, cfg.height, false, true);
        ASSERT_TRUE(static_cast<bool>(guard));
    }
    ASSERT_TRUE(gpu.TryRenderInteractiveGpuFrame(
        cfg, theme, 1.0f, 0.0f, false, 0xFF000000u, nullptr, false, false,
        pixels, &iters, nullptr, elapsedMs));
    ASSERT_EQ(static_cast<size_t>(cfg.width * cfg.height), pixels.size());

    // 2. FinishGpuMovieFrame called with null destination while full-frame accumulation is active
    //    must return false AND still clear accumulation state.
    ASSERT_TRUE(gpu.BeginGpuMovieFrame(cfg.width, cfg.height, false, true));
    ASSERT_FALSE(gpu.FinishGpuMovieFrame(cfg.width, cfg.height, nullptr, nullptr));
    ASSERT_TRUE(gpu.TryRenderInteractiveGpuFrame(
        cfg, theme, 1.0f, 0.0f, false, 0xFF000000u, nullptr, false, false,
        pixels, &iters, nullptr, elapsedMs));
    ASSERT_EQ(static_cast<size_t>(cfg.width * cfg.height), pixels.size());

    // 3. Switching execution mode away from Gpu while a ScopedGpuMovieFrame is active and calling
    //    Finish() must still abort movieFullFrameAccum so re-enabling Gpu renders cleanly.
    {
        ScopedGpuMovieFrame guard(gpu, cfg.width, cfg.height, false, true);
        ASSERT_TRUE(static_cast<bool>(guard));
        gpu.SetExecutionMode(ExecutionMode::Automatic);
        ASSERT_FALSE(guard.Finish(cfg.width, cfg.height, pixels.data(), nullptr));
    }
    gpu.SetExecutionMode(ExecutionMode::Gpu);
    ASSERT_TRUE(gpu.TryRenderInteractiveGpuFrame(
        cfg, theme, 1.0f, 0.0f, false, 0xFF000000u, nullptr, false, false,
        pixels, &iters, nullptr, elapsedMs));
    ASSERT_EQ(static_cast<size_t>(cfg.width * cfg.height), pixels.size());
}

TEST_CASE(Gpu, NewtonBitPackedBasinPrecisionAndLightingParityAcrossAllRoots)
{
    FractalEngine cpu(ExecutionMode::Automatic);
    FractalEngine gpu(ExecutionMode::Gpu, true);
    ASSERT_TRUE(gpu.IsGpuAvailable());

    FractalConfig cfg;
    cfg.fractalType = FractalType::Newton;
    cfg.width = 96;
    cfg.height = 72;
    cfg.SetCenter(0.0, 0.0);
    cfg.zoom = 1.5;
    cfg.maxIterations = 100;
    cfg.smooth = true;

    std::vector<float> cpuIters, gpuIters;
    std::vector<SubpixelSamples> cpuSubs;
    cpu.Compute(cfg, cpuIters, nullptr, &cpuSubs);

    ColorTheme theme(PresetTheme::Inferno);
    DirectionalLightingParams light{};
    light.enabled = true;
    light.azimuthDeg = 135.0f;
    light.elevationDeg = 45.0f;
    light.strength = 1.25f;

    const size_t total = static_cast<size_t>(cfg.width) * static_cast<size_t>(cfg.height);
    std::vector<uint32_t> cpuPixels(total);
    PaletteSettings newtonPal{};
    newtonPal.theme = theme;
    newtonPal.lighting = light;
    theme.Recolor(
        cpuIters, cpuPixels.data(), total,
        newtonPal,
        RecolorContext{ FractalType::Newton, cfg.width, &cpuSubs, true });

    std::vector<uint32_t> gpuPixels;
    double elapsedMs = 0.0;
    ASSERT_TRUE(gpu.TryRenderInteractiveGpuFrame(
        cfg, theme, 1.0f, 0.0f, false, 0xFF000000u,
        &light, false, false,
        gpuPixels, &gpuIters, nullptr, elapsedMs));
    ASSERT_EQ(total, gpuIters.size());

    // All 3 roots must appear and retain smooth fractional steps with symmetric precision on GPU & CPU.
    int rootCounts[3]{ 0, 0, 0 };
    int fractionalCounts[3]{ 0, 0, 0 };
    for (float v : gpuIters)
    {
        if (v < 0.0f) continue;
        int root = -1;
        float steps = 0.0f;
        DecodeNewtonIteration(v, root, steps);
        ASSERT_GE(root, 0);
        ASSERT_LE(root, 2);
        ++rootCounts[root];
        if (std::abs(steps - std::round(steps)) > 1e-3f)
        {
            ++fractionalCounts[root];
        }
    }
    ASSERT_GT(rootCounts[0], 50);
    ASSERT_GT(rootCounts[1], 50);
    ASSERT_GT(rootCounts[2], 50);
    ASSERT_GT(fractionalCounts[0], 20);
    ASSERT_GT(fractionalCounts[1], 20);
    ASSERT_GT(fractionalCounts[2], 20);

    // 3D directional lighting on Root 0/1/2 must closely match CPU without Root 2 terracing artifacts.
    ASSERT_LT(FilteredPixelError(cpuPixels, gpuPixels, cfg.width, cfg.height), 5.0);
}

TEST_CASE(Gpu, InteractiveFilterPaletteAndClampedLightingSafety)
{
    FractalEngine cpu(ExecutionMode::Automatic);
    FractalEngine gpu(ExecutionMode::Gpu, true);
    ASSERT_TRUE(gpu.IsGpuAvailable());

    FractalConfig cfg;
    cfg.fractalType = FractalType::Mandelbrot;
    cfg.width = 96;
    cfg.height = 72;
    cfg.SetCenter(-0.7436438870371587, 0.1318259042053119);
    cfg.zoom = 250.0;
    cfg.maxIterations = 400;
    cfg.smooth = true;

    ColorTheme theme(PresetTheme::Psychedelic);
    const size_t total = static_cast<size_t>(cfg.width) * static_cast<size_t>(cfg.height);

    std::vector<float> cpuIters;
    std::vector<SubpixelSamples> cpuSubs;
    cpu.Compute(cfg, cpuIters, nullptr, &cpuSubs);

    // High palette frequency makes band-limited deltaU filtering clearly visible;
    // interactive GPU must match CPU filterPalette=true closely.
    std::vector<uint32_t> cpuFiltered(total), cpuUnfiltered(total);
    PaletteSettings highFreqPal{};
    highFreqPal.theme = theme;
    highFreqPal.frequency = 12.0f;
    theme.Recolor(cpuIters, cpuFiltered.data(), total, highFreqPal,
        RecolorContext{ FractalType::Mandelbrot, cfg.width, &cpuSubs, true });
    theme.Recolor(cpuIters, cpuUnfiltered.data(), total, highFreqPal,
        RecolorContext{ FractalType::Mandelbrot, cfg.width, &cpuSubs, false });

    std::vector<uint32_t> gpuPixels;
    double elapsedMs = 0.0;
    ASSERT_TRUE(gpu.TryRenderInteractiveGpuFrame(
        cfg, theme, 12.0f, 0.0f, false, 0xFF000000u,
        nullptr, false, false,
        gpuPixels, nullptr, nullptr, elapsedMs));

    const double errFiltered = FilteredPixelError(cpuFiltered, gpuPixels, cfg.width, cfg.height);
    const double errUnfiltered = FilteredPixelError(cpuUnfiltered, gpuPixels, cfg.width, cfg.height);
    ASSERT_LT(errFiltered, 5.5);
    ASSERT_LT(errFiltered, errUnfiltered);

    // Extreme lightStrength (> 2.5) must clamp to 2.5, and degenerate zenith elevation (90 deg) must stay opaque/finite.
    DirectionalLightingParams extremeLight{};
    extremeLight.enabled = true;
    extremeLight.azimuthDeg = 135.0f;
    extremeLight.elevationDeg = 90.0f;
    extremeLight.strength = 50.0f;

    DirectionalLightingParams clampedLight = extremeLight;
    clampedLight.strength = 2.5f;

    std::vector<uint32_t> gpuExtreme, gpuClamped;
    ASSERT_TRUE(gpu.TryRenderInteractiveGpuFrame(
        cfg, theme, 1.0f, 0.0f, false, 0xFF000000u,
        &extremeLight, false, false,
        gpuExtreme, nullptr, nullptr, elapsedMs));
    ASSERT_TRUE(gpu.TryRenderInteractiveGpuFrame(
        cfg, theme, 1.0f, 0.0f, false, 0xFF000000u,
        &clampedLight, false, false,
        gpuClamped, nullptr, nullptr, elapsedMs));
    ASSERT_TRUE(gpuExtreme == gpuClamped);
    for (uint32_t px : gpuExtreme)
    {
        ASSERT_EQ(0xFFu, (px >> 24) & 0xFFu);
    }
}

TEST_CASE(Gpu, MultiPassCyclePersistenceAndDeepExpThresholdRouting)
{
    FractalEngine cpu(ExecutionMode::Automatic);
    FractalEngine gpu(ExecutionMode::Gpu, true);
    ASSERT_TRUE(gpu.IsGpuAvailable());

    // 1. Threshold check: resolution-aware NeedsGpuDeepExp activates on zoom >= 1e22 OR step < 1e-26.
    //    Non-EscapeTime coloring mode rejects GPU whenever NeedsGpuDeepExp is true, while EscapeTime accepts it.
    ASSERT_FALSE(detail::NeedsGpuDeepExp(9e21, 1000));
    ASSERT_TRUE(detail::NeedsGpuDeepExp(9e21, 40000));
    ASSERT_TRUE(detail::NeedsGpuDeepExp(1e22, 64));
    {
        FractalConfig cfg;
        cfg.width = 48;
        cfg.height = 36;
        cfg.SetCenter(
            BigFloat("-0.743643887037158704752191506114774"),
            BigFloat("0.131825904205311970493132056385139"));
        cfg.maxIterations = 500;

        cfg.zoom = 1e23;
        cfg.coloringMode = ColoringMode::OrbitTrapPoint;
        ASSERT_FALSE(gpu.CanUseGpu(cfg));

        cfg.coloringMode = ColoringMode::EscapeTime;
        ASSERT_TRUE(gpu.CanUseGpu(cfg));

        // Resolution-aware step < 1e-26 routing even when zoom < 1e22 (3 / (9e21 * 40000) = 8.33e-27 < 1e-26).
        cfg.zoom = 9e21;
        cfg.width = 40000;
        cfg.coloringMode = ColoringMode::OrbitTrapPoint;
        ASSERT_FALSE(gpu.CanUseGpu(cfg));
        cfg.coloringMode = ColoringMode::EscapeTime;
        ASSERT_TRUE(gpu.CanUseGpu(cfg));

        cfg.width = 1000;
        cfg.coloringMode = ColoringMode::OrbitTrapPoint;
        ASSERT_TRUE(gpu.CanUseGpu(cfg));
    }

    // 2. Multi-pass (> 2048 iter) PerturbLdsBla AND PerturbDeepExp with interior + boundary pixels
    //    must preserve Brent cycle detection across resume stages and match CPU closely.
    auto verifyMultiPass = [&](const BigFloat& cx, const BigFloat& cy, double zoom, int maxIter)
    {
        FractalConfig cfg;
        cfg.width = 48;
        cfg.height = 36;
        cfg.SetCenter(cx, cy);
        cfg.zoom = zoom;
        cfg.maxIterations = maxIter;
        cfg.smooth = true;
        ASSERT_TRUE(gpu.CanUseGpu(cfg));

        std::vector<float> cpuIters, gpuIters;
        cpu.Compute(cfg, cpuIters);
        gpu.Compute(cfg, gpuIters);
        ASSERT_EQ(cpuIters.size(), gpuIters.size());

        int interiorMatches = 0;
        int escapedMatches = 0;
        int totalCpuEscaped = 0;
        int classificationMismatches = 0;
        for (size_t i = 0; i < cpuIters.size(); ++i)
        {
            ASSERT_TRUE(std::isfinite(gpuIters[i]));
            if (cpuIters[i] < 0.0f && gpuIters[i] < 0.0f)
            {
                ++interiorMatches;
            }
            else if (cpuIters[i] >= 0.0f && gpuIters[i] >= 0.0f)
            {
                ++totalCpuEscaped;
                if (std::abs(cpuIters[i] - gpuIters[i]) <= 2.0f)
                {
                    ++escapedMatches;
                }
            }
            else
            {
                if (cpuIters[i] >= 0.0f) ++totalCpuEscaped;
                ++classificationMismatches;
            }
        }
        const int totalPixels = static_cast<int>(cpuIters.size());
        ASSERT_LT(classificationMismatches, totalPixels * 5 / 100);
        ASSERT_GT(interiorMatches + escapedMatches, totalPixels * 90 / 100);
        if (totalCpuEscaped > 0)
        {
            ASSERT_GT(static_cast<double>(escapedMatches) / static_cast<double>(totalCpuEscaped), 0.90);
        }
    };

    // Period-3 minibrot boundary in PerturbLdsBla multi-pass (zoom = 1e17, maxIter = 4500)
    verifyMultiPass(
        BigFloat("-1.99999999655308045362110874015473483139206276235932946992201526"),
        BigFloat(0.0),
        1.5e17,
        4500);

    // Above new 1e22 threshold in PerturbDeepExp multi-pass (zoom = 1e24, maxIter = 4500)
    verifyMultiPass(
        BigFloat("-0.743643887037158704752191506114774"),
        BigFloat("0.131825904205311970493132056385139"),
        1e24,
        4500);

    // 3. Extreme-zoom & escaping exterior PerturbDeepExp (zoom = 1e40 and zoom = 1e295 near MaxZoom):
    //    escaped exterior pixels must match CPU reference (never misclassified as interior or zeroed).
    for (double extremeZoom : { 1e40, 1e295 })
    {
        FractalConfig cfg;
        cfg.width = 24;
        cfg.height = 18;
        cfg.SetCenter(BigFloat(-2.0), BigFloat(0.5));
        cfg.zoom = extremeZoom;
        cfg.maxIterations = 200;
        cfg.smooth = true;
        ASSERT_TRUE(gpu.CanUseGpu(cfg));

        std::vector<float> cpuIters, gpuIters;
        cpu.Compute(cfg, cpuIters);
        gpu.Compute(cfg, gpuIters);
        ASSERT_EQ(cpuIters.size(), gpuIters.size());
        for (size_t i = 0; i < gpuIters.size(); ++i)
        {
            ASSERT_TRUE(std::isfinite(gpuIters[i]));
            ASSERT_GT(gpuIters[i], 0.5f);
            ASSERT_NEAR(cpuIters[i], gpuIters[i], 0.25f);
        }
    }
}

TEST_CASE(Gpu, CanSupportConfigMatrixCoversAllBranches)
{
    FractalEngine gpu(ExecutionMode::Gpu, true);
    ASSERT_TRUE(gpu.IsGpuAvailable());

    auto baseCfg = []()
    {
        FractalConfig c;
        c.width = 64;
        c.height = 48;
        c.SetCenter(-0.5, 0.0);
        c.zoom = 1.0;
        c.maxIterations = 256;
        return c;
    };

    // 1. Invalid dimensions, iteration counts, and zooms are always rejected.
    {
        auto c = baseCfg(); c.width = 0; ASSERT_FALSE(gpu.CanUseGpu(c));
        c = baseCfg(); c.height = 0; ASSERT_FALSE(gpu.CanUseGpu(c));
        c = baseCfg(); c.maxIterations = -1; ASSERT_FALSE(gpu.CanUseGpu(c));
        c = baseCfg(); c.zoom = 0.0; ASSERT_FALSE(gpu.CanUseGpu(c));
        c = baseCfg(); c.zoom = -2.0; ASSERT_FALSE(gpu.CanUseGpu(c));
        c = baseCfg(); c.zoom = std::numeric_limits<double>::quiet_NaN(); ASSERT_FALSE(gpu.CanUseGpu(c));
        c = baseCfg(); c.zoom = std::numeric_limits<double>::infinity(); ASSERT_FALSE(gpu.CanUseGpu(c));
    }

    // 2. Shallow zoom (< GpuPerturbationThreshold): all 8 fractals supported; non-finite center rejected.
    for (FractalType t : { FractalType::Mandelbrot, FractalType::BurningShip, FractalType::Tricorn,
                           FractalType::Celtic, FractalType::Buffalo, FractalType::CubicMultibrot,
                           FractalType::Phoenix, FractalType::Newton })
    {
        auto c = baseCfg();
        c.fractalType = t;
        ASSERT_TRUE(gpu.CanUseGpu(c));
    }
    {
        auto c = baseCfg();
        c.hpCenterX = BigFloat::FromMantExp(1.0, 2000); // CenterX() overflows to +inf
        ASSERT_FALSE(gpu.CanUseGpu(c));
    }

    // 3. Julia set rules: only shallow Mandelbrot & BurningShip with finite bounded bailout.
    {
        auto c = baseCfg();
        c.juliaSet = true;
        c.juliaX = BigFloat(-0.75);
        c.juliaY = BigFloat(0.11);
        c.fractalType = FractalType::Mandelbrot;
        ASSERT_TRUE(gpu.CanUseGpu(c));
        c.fractalType = FractalType::BurningShip;
        ASSERT_TRUE(gpu.CanUseGpu(c));
        c.fractalType = FractalType::Tricorn;
        ASSERT_FALSE(gpu.CanUseGpu(c));
        c.fractalType = FractalType::Newton;
        ASSERT_FALSE(gpu.CanUseGpu(c));
        c.fractalType = FractalType::Mandelbrot;
        c.zoom = 20.0;
        ASSERT_FALSE(gpu.CanUseGpu(c));
        c.zoom = 1.0;
        c.juliaX = BigFloat(1e20);
        ASSERT_FALSE(gpu.CanUseGpu(c));
    }

    // 4. Deep perturbation rules (>= GpuPerturbationThreshold).
    {
        auto c = baseCfg();
        c.zoom = 200.0;
        for (FractalType supported : { FractalType::Mandelbrot, FractalType::Tricorn,
                                       FractalType::BurningShip, FractalType::Buffalo })
        {
            c.fractalType = supported;
            ASSERT_TRUE(gpu.CanUseGpu(c));
        }
        for (FractalType cpuOnly : { FractalType::Celtic, FractalType::CubicMultibrot,
                                     FractalType::Phoenix, FractalType::Newton })
        {
            c.fractalType = cpuOnly;
            ASSERT_FALSE(gpu.CanUseGpu(c));
        }

        // Tricorn rejects extreme zoom > kGpuTricornMaxZoom (1e20).
        c.fractalType = FractalType::Tricorn;
        c.zoom = 1e25;
        ASSERT_FALSE(gpu.CanUseGpu(c));

        // Ultra-deep Mandelbrot supports EscapeTime but rejects orbit-trap / stripe coloring modes.
        c.fractalType = FractalType::Mandelbrot;
        c.zoom = 1e35;
        c.coloringMode = ColoringMode::EscapeTime;
        ASSERT_TRUE(gpu.CanUseGpu(c));
        c.coloringMode = ColoringMode::StripeAverage;
        ASSERT_FALSE(gpu.CanUseGpu(c));
        c.coloringMode = ColoringMode::OrbitTrapPoint;
        ASSERT_FALSE(gpu.CanUseGpu(c));
    }
}





