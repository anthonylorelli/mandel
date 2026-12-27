#include "pch.h"
#include "TestHarness.h"
#include "FractalEngine.h"
#include "JuliaView.h"
#include "FramePresentation.h"
#include "ViewState.h"
#include "BackgroundRenderer.h"
#include <condition_variable>
#include <mutex>

using namespace Fractal;

namespace
{
    FractalConfig JuliaConfig(double cx, double cy)
    {
        FractalConfig config;
        config.juliaSet = true;
        config.juliaX = BigFloat(cx); config.juliaY = BigFloat(cy);
        config.SetCenter(0.0, 0.0);
        config.width = 64; config.height = 48; config.zoom = 0.75; config.maxIterations = 200;
        return config;
    }

    float QuadraticOrbit(double zr, double zi, double cx, double cy, int maxIter)
    {
        const double bailout = std::max(16.0, 4.0 * std::hypot(cx, cy));
        for (int i = 0; i < maxIter; ++i)
        {
            if (zr * zr + zi * zi > bailout) return static_cast<float>(i);
            const double next = zr * zr - zi * zi + cx;
            zi = 2.0 * zr * zi + cy;
            zr = next;
        }
        return -1.0f;
    }
}

TEST_CASE(Julia, ZeroParameterProducesTheFilledUnitDisk)
{
    auto config = JuliaConfig(0.0, 0.0);
    FractalEngine engine;
    std::vector<float> pixels;
    engine.Compute(config, pixels);
    for (int y = 0; y < config.height; ++y)
        for (int x = 0; x < config.width; ++x)
        {
            double zr, zi;
            FractalEngine::ScreenToComplex(x, y, config.width, config.height, 0, 0, config.zoom, zr, zi);
            ASSERT_EQ(zr * zr + zi * zi < 1.0, pixels[static_cast<size_t>(y) * config.width + x] < 0);
        }
}

TEST_CASE(Julia, FixedParameterAndVaryingInitialPointMatchQuadraticOrbits)
{
    FractalEngine engine;
    for (auto parameter : { std::pair{-1.0,0.0}, std::pair{-0.8,0.156}, std::pair{3.0,2.0} })
    {
        auto config = JuliaConfig(parameter.first, parameter.second);
        config.smooth = false;
        std::vector<float> pixels;
        engine.Compute(config, pixels);
        for (int y = 0; y < config.height; ++y)
            for (int x = 0; x < config.width; ++x)
            {
                double zr, zi;
                FractalEngine::ScreenToComplex(x, y, config.width, config.height, 0, 0, config.zoom, zr, zi);
                ASSERT_EQ(QuadraticOrbit(zr, zi, parameter.first, parameter.second, config.maxIterations),
                    pixels[static_cast<size_t>(y) * config.width + x]);
            }
    }
}

TEST_CASE(Julia, RepeatingOrbitShortcutPreservesHighIterationResults)
{
    FractalEngine engine;
    for (auto c : { std::pair{0.0, 0.0}, std::pair{-1.0, 0.0},
        std::pair{-0.12, 0.65}, std::pair{-0.75, 0.0} })
    {
        auto config = JuliaConfig(c.first, c.second);
        config.width = 24; config.height = 16;
        config.maxIterations = 10000;
        config.smooth = false;
        std::vector<float> pixels;
        engine.Compute(config, pixels);
        for (int y = 0; y < config.height; ++y)
            for (int x = 0; x < config.width; ++x)
            {
                double zr, zi;
                FractalEngine::ScreenToComplex(x, y, config.width, config.height, 0, 0, config.zoom, zr, zi);
                ASSERT_EQ(QuadraticOrbit(zr, zi, c.first, c.second, config.maxIterations),
                    pixels[static_cast<size_t>(y) * config.width + x]);
            }
    }
}

TEST_CASE(Julia, DeepZoomResolvesPointsOnOppositeSidesOfTheUnitCircle)
{
    auto config = JuliaConfig(0.0, 0.0);
    config.SetCenter(1.0, 0.0);
    config.zoom = 1e25; config.width = 8; config.height = 4; config.maxIterations = 300;
    FractalEngine engine;
    std::vector<float> pixels;
    std::vector<SubpixelSamples> samples;
    engine.Compute(config, pixels, nullptr, &samples);
    ASSERT_FALSE(samples.empty());
    for (int y = 0; y < config.height; ++y)
        for (int x = 0; x < config.width; ++x)
            ASSERT_EQ(x < config.width / 2, pixels[y * config.width + x] < 0);
    for (auto value : pixels) ASSERT_TRUE(std::isfinite(value));
    std::atomic<bool> cancel{true};
    engine.Compute(config, pixels, &cancel, &samples);
    ASSERT_TRUE(samples.empty());
}

TEST_CASE(Julia, DeepJuliaRetainsParameterChangesSmallerThanDoubleCoordinateSpacing)
{
    auto config = JuliaConfig(0.0, 0.0);
    config.juliaX = BigFloat(1e-25);
    config.SetCenter(1.0, 0.0);
    config.zoom = 1e25; config.width = 8; config.height = 4; config.maxIterations = 300;
    FractalEngine engine;
    std::vector<float> pixels;
    engine.Compute(config, pixels);
    // The repelling fixed point moves from 1 to approximately 1-c. Only the leftmost
    // column lies inside this shifted Julia boundary; rounding c into z would lose it.
    for (int y = 0; y < config.height; ++y)
        for (int x = 0; x < config.width; ++x)
            ASSERT_EQ(x == 0, pixels[y * config.width + x] < 0);
}

TEST_CASE(Julia, CriticalPointDisplacementsSurviveDoubleExponentUnderflow)
{
    auto config = JuliaConfig(-2.0, 0.0);
    config.zoom = 1e200; config.width = 2; config.height = 2; config.maxIterations = 1000;
    FractalEngine engine;
    std::vector<float> pixels;
    engine.Compute(config, pixels);
    // K(-2) is the real interval [-2,2]. Every sample here has a nonzero imaginary
    // component, so it must escape even though its first squared displacement is ~1e-400.
    for (auto value : pixels)
    {
        ASSERT_GE(value, 0.0f);
        ASSERT_TRUE(std::isfinite(value));
    }
}

TEST_CASE(Julia, SupersamplesMatchAFullDoubleResolutionJuliaGrid)
{
    auto config = JuliaConfig(-1.0, 0.0);
    FractalEngine engine;
    std::vector<float> pixels, full;
    std::vector<SubpixelSamples> samples;
    engine.Compute(config, pixels, nullptr, &samples);
    auto doubled = config;
    doubled.width *= 2; doubled.height *= 2;
    engine.Compute(doubled, full);
    ASSERT_FALSE(samples.empty());
    for (const auto& sample : samples)
    {
        const int x = sample.pixelIndex % config.width, y = sample.pixelIndex / config.width;
        for (int s = 0; s < 4; ++s)
            ASSERT_NEAR(full[(y * 2 + s / 2) * doubled.width + x * 2 + s % 2], sample.iterations[s], 1e-4);
    }
}

TEST_CASE(Julia, SelectionAndMarkerRetainDeepMandelbrotCoordinates)
{
    FractalConfig view;
    view.width = 600; view.height = 400; view.zoom = 1e100;
    view.SetCenter(-0.75, 0.125);
    const auto [x, y] = ViewportPoint(view, 312.25, 187.75);
    ASSERT_FALSE(x == view.hpCenterX);
    ASSERT_EQ(x.ToDouble(), view.CenterX());
    const auto point = ProjectPoint(view, x, y);
    ASSERT_NEAR(312.25, point.first, 1e-9);
    ASSERT_NEAR(187.75, point.second, 1e-9);
}

TEST_CASE(Julia, OverviewFitsBothAspectRatiosAndRetainsTheParameter)
{
    for (auto dimensions : { std::pair{800,300}, std::pair{300,800} })
    {
        auto view = JuliaConfig(-0.8, 0.156);
        view.width = dimensions.first; view.height = dimensions.second;
        ResetJuliaView(view);
        ASSERT_TRUE(view.juliaSet);
        ASSERT_TRUE(view.juliaX == BigFloat(-0.8));
        ASSERT_TRUE(view.hpCenterX.IsZero());
        const double span = 3.0 / view.zoom;
        ASSERT_GE(span, 4.0);
        ASSERT_GE(span * view.height / view.width, 4.0);
    }
}

TEST_CASE(Julia, FrameCoverageRejectsAnotherParameterOrTheMandelbrotPlane)
{
    auto view = JuliaConfig(0.0, 0.0);
    auto frame = AnimationRenderConfig(view);
    ASSERT_TRUE(FrameCoversViewport(frame, view));
    view.juliaX = BigFloat(-1.0);
    ASSERT_FALSE(FrameCoversViewport(frame, view));
    view = FrameViewport(frame, view.width, view.height);
    view.juliaSet = false;
    ASSERT_FALSE(FrameCoversViewport(frame, view));
}

TEST_CASE(Julia, SharingIncludesTheFixedParameterAtFullPrecision)
{
    auto view = JuliaConfig(0.0, 0.0);
    view.juliaX = BigFloat(-0.75) + BigFloat(1e-100);
    view.juliaY = BigFloat(0.125);
    ColorTheme theme;
    const auto json = SerializeViewState(view, theme, 1, 0, false, 0xFF000000);
    ASSERT_TRUE(json.find(L"\"fractalType\": \"Julia Set\"") != std::wstring::npos);
    ASSERT_TRUE(json.find(view.juliaX.ToWString(308)) != std::wstring::npos);
    ASSERT_TRUE(json.find(L"juliaParameterY") != std::wstring::npos);
    view.juliaSet = false;
    ASSERT_TRUE(SerializeViewState(view, theme, 1, 0, false, 0xFF000000).find(L"juliaParameter") == std::wstring::npos);
}

TEST_CASE(Julia, BackgroundRendererPublishesOnlyTheLatestSelectedParameter)
{
    std::mutex mutex;
    std::condition_variable ready;
    BackgroundRenderer renderer([&] { std::lock_guard lock(mutex); ready.notify_one(); });
    auto first = JuliaConfig(0.0, 0.0), next = JuliaConfig(-1.0, 0.0);
    renderer.Submit(first);
    renderer.Submit(next);
    std::vector<float> pixels, expected;
    std::optional<RenderResult> frame;
    {
        std::unique_lock lock(mutex);
        ASSERT_TRUE(ready.wait_for(lock, std::chrono::seconds(5), [&]
        {
            frame = renderer.TakeCompleted(pixels);
            return frame.has_value();
        }));
    }
    ASSERT_TRUE(frame.has_value());
    ASSERT_FALSE(frame->error != nullptr);
    ASSERT_TRUE(frame->config.juliaX == next.juliaX);
    ASSERT_TRUE(frame->config.juliaY == next.juliaY);
    FractalEngine{}.Compute(next, expected);
    ASSERT_TRUE(pixels == expected);
}

TEST_CASE(Julia, BurningShipJuliaMatchesFoldedOrbitsAndDeepZoom)
{
    ASSERT_TRUE(SupportsJuliaCompanion(FractalType::Mandelbrot));
    ASSERT_TRUE(SupportsJuliaCompanion(FractalType::BurningShip));
    ASSERT_FALSE(SupportsJuliaCompanion(FractalType::Tricorn));
    ASSERT_FALSE(SupportsJuliaCompanion(FractalType::Newton));

    auto burningShipOrbit = [](double zr, double zi, double cx, double cy, int maxIter) -> float
    {
        const double bailout = std::max(16.0, 4.0 * std::hypot(cx, cy));
        for (int i = 0; i < maxIter; ++i)
        {
            if (zr * zr + zi * zi > bailout) return static_cast<float>(i);
            const double next = zr * zr - zi * zi + cx;
            zi = -2.0 * std::abs(zr * zi) + cy;
            zr = next;
        }
        return -1.0f;
    };

    FractalEngine engine;
    for (auto parameter : { std::pair{-0.45, 0.5}, std::pair{-1.75, 0.03}, std::pair{0.0, 0.0} })
    {
        auto config = JuliaConfig(parameter.first, parameter.second);
        config.fractalType = FractalType::BurningShip;
        config.smooth = false;
        std::vector<float> pixels;
        engine.Compute(config, pixels);
        for (int y = 0; y < config.height; ++y)
            for (int x = 0; x < config.width; ++x)
            {
                double zr, zi;
                FractalEngine::ScreenToComplex(x, y, config.width, config.height, 0, 0, config.zoom, zr, zi);
                ASSERT_EQ(burningShipOrbit(zr, zi, parameter.first, parameter.second, config.maxIterations),
                    pixels[static_cast<size_t>(y) * config.width + x]);
            }

        ResetJuliaView(config);
        ASSERT_TRUE(config.fractalType == FractalType::BurningShip);
    }

    // Deep zoom on Burning Ship Julia set with c = (0, 0) at the unit circle boundary
    auto deepConfig = JuliaConfig(0.0, 0.0);
    deepConfig.fractalType = FractalType::BurningShip;
    deepConfig.SetCenter(1.0, 0.0);
    deepConfig.zoom = 1e25;
    deepConfig.width = 8;
    deepConfig.height = 4;
    deepConfig.maxIterations = 300;
    std::vector<float> deepPixels;
    engine.Compute(deepConfig, deepPixels);
    for (int y = 0; y < deepConfig.height; ++y)
        for (int x = 0; x < deepConfig.width; ++x)
            ASSERT_EQ(x < deepConfig.width / 2, deepPixels[y * deepConfig.width + x] < 0);

    // Deep zoom on Burning Ship Julia with NON-ZERO c = (-0.45, 0.5) (exercises folded Burning Ship perturbation,
    // not Mandelbrot or unit-disk fast-skip) and verifies continuity against shallow just below DeepZoomThreshold.
    {
        auto bsShallow = JuliaConfig(-1.75, 0.03);
        bsShallow.fractalType = FractalType::BurningShip;
        bsShallow.width = 16;
        bsShallow.height = 12;
        bsShallow.SetCenter(0.0, 0.0);
        bsShallow.zoom = 5e10; // Below DeepZoomThreshold
        bsShallow.maxIterations = 250;
        bsShallow.smooth = true;

        auto bsDeep = bsShallow;
        bsDeep.zoom = 1.5e11; // Above DeepZoomThreshold (perturbation)

        auto mandelDeep = bsDeep;
        mandelDeep.fractalType = FractalType::Mandelbrot;

        std::vector<float> shallowIters, deepIters, mandelIters;
        engine.Compute(bsShallow, shallowIters);
        engine.Compute(bsDeep, deepIters);
        engine.Compute(mandelDeep, mandelIters);
        ASSERT_EQ(shallowIters.size(), deepIters.size());
        for (float v : deepIters) ASSERT_TRUE(std::isfinite(v));
        // Burning Ship deep Julia center matches shallow reference closely and differs from Mandelbrot Julia at same c.
        const size_t midIdx = static_cast<size_t>(bsDeep.height / 2) * bsDeep.width + (bsDeep.width / 2);
        ASSERT_GT(deepIters[midIdx], 0.0f);
        ASSERT_NEAR(shallowIters[midIdx], deepIters[midIdx], 0.5f);
        ASSERT_FALSE(deepIters == mandelIters);
    }

    ColorTheme theme;
    const auto json = SerializeViewState(deepConfig, theme, 1, 0, false, 0xFF000000);
    ASSERT_TRUE(json.find(L"\"fractalType\": \"Burning Ship Julia Set\"") != std::wstring::npos);
}

TEST_CASE(Julia, DistanceEstimateAndInteriorColoringWorkAcrossShallowAndDeepMandelbrotAndBurningShip)
{
    FractalEngine engine(ExecutionMode::Automatic);

    // 1. Superattracting c = 0 unit disk: DEM rises monotonically toward |z| = 1 from outside,
    //    and InteriorDistance rises monotonically from |z| = 0 toward |z| = 1 inside (unit-disk fast skip bypassed).
    {
        auto cfg = JuliaConfig(0.0, 0.0);
        cfg.width = 41;
        cfg.height = 31;
        cfg.zoom = 1.0;
        cfg.maxIterations = 200;
        cfg.coloringMode = ColoringMode::DistanceEstimate;
        cfg.interiorColoringMode = InteriorColoringMode::InteriorDistance;

        std::vector<float> iters;
        engine.Compute(cfg, iters);
        ASSERT_EQ(static_cast<size_t>(cfg.width * cfg.height), iters.size());

        const int cy = cfg.height / 2;
        const int cx = cfg.width / 2; // z = (0, 0)
        // Center |z|=0 -> smallest interior phase; mid-disk |z|~0.5 -> medium; near rim |z|~0.85 -> larger.
        const float vCenter = iters[static_cast<size_t>(cy) * cfg.width + cx];
        const float vMid = iters[static_cast<size_t>(cy) * cfg.width + (cx + 7)];
        const float vNearRim = iters[static_cast<size_t>(cy) * cfg.width + (cx + 12)];
        ASSERT_TRUE(IsColoredInterior(vCenter));
        ASSERT_TRUE(IsColoredInterior(vMid));
        ASSERT_TRUE(IsColoredInterior(vNearRim));
        ASSERT_LT(DecodeInteriorPotential(vCenter), DecodeInteriorPotential(vMid));
        ASSERT_LT(DecodeInteriorPotential(vMid), DecodeInteriorPotential(vNearRim));

        // Exterior right of unit circle: closer to |z|=1 must have larger DEM potential than far out.
        const float vExtNear = iters[static_cast<size_t>(cy) * cfg.width + (cx + 15)];
        const float vExtFar = iters[static_cast<size_t>(cy) * cfg.width + (cfg.width - 1)];
        ASSERT_GE(vExtNear, 0.0f);
        ASSERT_GE(vExtFar, 0.0f);
        ASSERT_GT(vExtNear, vExtFar);
    }

    // 2. Basilica (c = -1, period-2) and attracting c = -0.5 + 0.1i across all 3 non-solid interior modes + DEM
    //    for both shallow (zoom = 1.0) and deep perturbation (zoom = 1e14) and ultra-deep (zoom = 1e25).
    for (auto [jx, jy] : std::array<std::pair<double, double>, 2>{{ { -1.0, 0.0 }, { -0.5, 0.1 } }})
    {
        for (InteriorColoringMode imode : { InteriorColoringMode::AtomDomain,
                                            InteriorColoringMode::MinOrbit,
                                            InteriorColoringMode::InteriorDistance })
        {
            auto cfg = JuliaConfig(jx, jy);
            cfg.width = 36;
            cfg.height = 28;
            cfg.zoom = 1.0;
            cfg.maxIterations = 250;
            cfg.coloringMode = ColoringMode::DistanceEstimate;
            cfg.interiorColoringMode = imode;

            std::vector<float> iters;
            engine.Compute(cfg, iters);
            int escaped = 0, coloredInt = 0;
            for (float v : iters)
            {
                ASSERT_TRUE(std::isfinite(v));
                ASSERT_FALSE(IsSolidInterior(v));
                if (v >= 0.0f) ++escaped;
                else if (IsColoredInterior(v)) ++coloredInt;
            }
            ASSERT_GT(escaped, 20);
            ASSERT_GT(coloredInt, 20);
        }

        // Deep perturbation (zoom = 1e14) and extended/exact (zoom = 1e25) inside interior AND on Julia boundary.
        for (double z : { 1e14, 1e25 })
        {
            auto deep = JuliaConfig(jx, jy);
            deep.width = 16;
            deep.height = 12;
            deep.SetCenter(0.0, 0.0);
            deep.zoom = z;
            deep.maxIterations = 250;
            deep.coloringMode = ColoringMode::DistanceEstimate;
            deep.interiorColoringMode = InteriorColoringMode::InteriorDistance;

            std::vector<float> iters;
            engine.Compute(deep, iters);
            int coloredInt = 0;
            for (float v : iters)
            {
                ASSERT_TRUE(std::isfinite(v));
                if (IsColoredInterior(v)) ++coloredInt;
            }
            ASSERT_GT(coloredInt, 10);
        }
    }

    // 2b. Deep Mandelbrot Julia DEM + InteriorDistance centered on Basilica's exact real fixed point
    //     z = (1 + sqrt(5)) / 2 (~1.6180339887498948482) so BOTH escaped DEM and colored interior execute at zoom = 1e14.
    {
        auto bnd = JuliaConfig(-1.0, 0.0);
        bnd.width = 24;
        bnd.height = 18;
        bnd.SetCenter(BigFloat("1.6180339887498948482045868343656"), BigFloat(0.0));
        bnd.zoom = 1e14;
        bnd.maxIterations = 300;
        bnd.coloringMode = ColoringMode::DistanceEstimate;
        bnd.interiorColoringMode = InteriorColoringMode::InteriorDistance;

        std::vector<float> iters;
        engine.Compute(bnd, iters);
        int escaped = 0, coloredInt = 0;
        float minEsc = 1e30f, maxEsc = -1e30f;
        for (float v : iters)
        {
            ASSERT_TRUE(std::isfinite(v));
            if (v >= 0.0f)
            {
                ++escaped;
                minEsc = std::min(minEsc, v);
                maxEsc = std::max(maxEsc, v);
            }
            else if (IsColoredInterior(v))
            {
                ++coloredInt;
            }
        }
        ASSERT_GT(escaped, 20);
        ASSERT_GT(coloredInt, 20);
        ASSERT_GT(maxEsc - minEsc, 0.05f);
    }

    // 3. Burning Ship Julia with DEM and all 3 non-solid interior modes (shallow & deep).
    for (InteriorColoringMode imode : { InteriorColoringMode::AtomDomain,
                                        InteriorColoringMode::MinOrbit,
                                        InteriorColoringMode::InteriorDistance })
    {
        auto bs = JuliaConfig(-0.45, 0.5);
        bs.fractalType = FractalType::BurningShip;
        bs.width = 36;
        bs.height = 28;
        bs.zoom = 1.0;
        bs.maxIterations = 250;
        bs.coloringMode = ColoringMode::DistanceEstimate;
        bs.interiorColoringMode = imode;

        std::vector<float> iters;
        engine.Compute(bs, iters);
        int escaped = 0, coloredInt = 0;
        for (float v : iters)
        {
            ASSERT_TRUE(std::isfinite(v));
            ASSERT_FALSE(IsSolidInterior(v));
            if (v >= 0.0f) ++escaped;
            else if (IsColoredInterior(v)) ++coloredInt;
        }
        ASSERT_GT(escaped, 20);
        ASSERT_GT(coloredInt, 10);
    }

    // Deep Burning Ship Julia at unit circle boundary (c = 0) AND at non-zero c = (-0.45, 0.5)
    {
        auto deepBs = JuliaConfig(0.0, 0.0);
        deepBs.fractalType = FractalType::BurningShip;
        deepBs.SetCenter(1.0, 0.0);
        deepBs.zoom = 1e25;
        deepBs.width = 12;
        deepBs.height = 8;
        deepBs.maxIterations = 250;
        deepBs.coloringMode = ColoringMode::DistanceEstimate;
        deepBs.interiorColoringMode = InteriorColoringMode::InteriorDistance;

        std::vector<float> iters;
        engine.Compute(deepBs, iters);
        int escaped = 0, coloredInt = 0;
        for (float v : iters)
        {
            ASSERT_TRUE(std::isfinite(v));
            if (v >= 0.0f) ++escaped;
            else if (IsColoredInterior(v)) ++coloredInt;
        }
        ASSERT_GT(escaped, 10);
        ASSERT_GT(coloredInt, 10);

        // Non-zero c = (-0.45, 0.5) deep Burning Ship Julia DEM + InteriorDistance
        auto deepBsNonZero = JuliaConfig(-0.45, 0.5);
        deepBsNonZero.fractalType = FractalType::BurningShip;
        deepBsNonZero.SetCenter(0.0, 0.0);
        deepBsNonZero.zoom = 1e14;
        deepBsNonZero.width = 16;
        deepBsNonZero.height = 12;
        deepBsNonZero.maxIterations = 250;
        deepBsNonZero.coloringMode = ColoringMode::DistanceEstimate;
        deepBsNonZero.interiorColoringMode = InteriorColoringMode::InteriorDistance;

        std::vector<float> nzIters;
        engine.Compute(deepBsNonZero, nzIters);
        ASSERT_EQ(static_cast<size_t>(16 * 12), nzIters.size());
        for (float v : nzIters)
        {
            ASSERT_TRUE(std::isfinite(v));
            ASSERT_FALSE(IsSolidInterior(v));
        }
    }

    // 4. High-iteration attracting Julia (c = -0.5 + 0.1i, |mu| ~ 0.68, maxIterations = 2400):
    //    negative dzExp rescaling must prevent |dz_n| ~ |mu|^n from underflowing to 0 in double,
    //    preserving smooth Koenigs interior distance variation across the Fatou interior.
    {
        auto attr = JuliaConfig(-0.5, 0.1);
        attr.width = 25;
        attr.height = 19;
        attr.zoom = 1.2;
        attr.maxIterations = 2400;
        attr.interiorColoringMode = InteriorColoringMode::InteriorDistance;

        std::vector<float> iters;
        engine.Compute(attr, iters);
        float minPhase = 1e30f;
        float maxPhase = -1.0f;
        int coloredInt = 0;
        for (float v : iters)
        {
            ASSERT_TRUE(std::isfinite(v));
            if (IsColoredInterior(v))
            {
                ++coloredInt;
                const float p = DecodeInteriorPotential(v);
                minPhase = std::min(minPhase, p);
                maxPhase = std::max(maxPhase, p);
            }
        }
        ASSERT_GT(coloredInt, 30);
        ASSERT_GT(maxPhase - minPhase, 0.25f);
    }
}

TEST_CASE(Julia, ErrorGuardsAndBurningShipOrbitTrapModes)
{
    FractalEngine engine(ExecutionMode::Automatic);
    std::vector<float> iters;

    // 1. Unsupported fractal types with juliaSet = true throw std::invalid_argument.
    for (FractalType badType : { FractalType::Tricorn, FractalType::Celtic, FractalType::Newton })
    {
        auto cfg = JuliaConfig(-0.5, 0.2);
        cfg.fractalType = badType;
        ASSERT_THROWS(engine.Compute(cfg, iters), std::invalid_argument);
    }

    // 2. Overflowing Julia parameter (ToDouble() == +inf) throws std::invalid_argument.
    {
        auto hugeC = JuliaConfig(0.0, 0.0);
        hugeC.juliaX = BigFloat::FromMantExp(1.0, 2000);
        ASSERT_THROWS(engine.Compute(hugeC, iters), std::invalid_argument);
    }

    // 3. Zero dimensions return safely without throwing and clear stale subpixels.
    {
        auto zeroCfg = JuliaConfig(-0.75, 0.1);
        zeroCfg.width = 0;
        std::vector<SubpixelSamples> subs{ { 0, 1.0f, { 1.0f, 1.0f, 1.0f, 1.0f } } };
        ASSERT_EQ(0.0, engine.Compute(zeroCfg, iters, nullptr, &subs));
        ASSERT_TRUE(subs.empty());
    }

    // 4. Large finite parameter |c| > 4 expands bailout cleanly without NaN and escapes everywhere.
    {
        auto farC = JuliaConfig(10.0, 0.0);
        farC.width = 16;
        farC.height = 12;
        farC.maxIterations = 50;
        engine.Compute(farC, iters);
        ASSERT_EQ(static_cast<size_t>(16 * 12), iters.size());
        for (float v : iters)
        {
            ASSERT_TRUE(std::isfinite(v));
            ASSERT_GE(v, 0.0f);
        }
    }

    // 5. StripeAverage and all OrbitTrap modes produce distinct finite potentials on Burning Ship Julia.
    std::vector<std::vector<float>> bsModes;
    for (ColoringMode mode : { ColoringMode::EscapeTime, ColoringMode::StripeAverage,
                               ColoringMode::OrbitTrapPoint, ColoringMode::OrbitTrapCross,
                               ColoringMode::OrbitTrapRing })
    {
        auto bs = JuliaConfig(-0.45, 0.5);
        bs.fractalType = FractalType::BurningShip;
        bs.width = 32;
        bs.height = 24;
        bs.zoom = 1.0;
        bs.maxIterations = 150;
        bs.coloringMode = mode;
        std::vector<float> out;
        engine.Compute(bs, out);
        int escaped = 0;
        for (float v : out)
        {
            ASSERT_TRUE(std::isfinite(v));
            if (v >= 0.0f) ++escaped;
        }
        ASSERT_GT(escaped, 20);
        bsModes.push_back(std::move(out));
    }
    for (size_t i = 0; i < bsModes.size(); ++i)
    {
        for (size_t j = i + 1; j < bsModes.size(); ++j)
        {
            ASSERT_FALSE(bsModes[i] == bsModes[j]);
        }
    }
}

