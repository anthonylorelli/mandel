#include "pch.h"
#include "TestHarness.h"
#include "FractalEngine.h"
#include "DeepReferenceCache.h"
#include "FractalFormulas.h"
#include "ViewStateJson.h"
#include <bit>
#include <set>

using namespace Fractal;

TEST_CASE(FractalEngine, Compute_MandelbrotCardioidAndBulb)
{
    FractalEngine engine;
    FractalConfig config;
    config.fractalType = FractalType::Mandelbrot;
    config.width = 65;
    config.height = 65;
    config.SetCenter(0.0, 0.0);
    config.zoom = 1.0;
    config.maxIterations = 100;
    config.smooth = true;

    std::vector<float> iterations;
    engine.Compute(config, iterations);

    ASSERT_EQ(static_cast<size_t>(65 * 65), iterations.size());

    // Center pixel (32, 32) on an odd 65x65 grid is exact (centerX, centerY).
    const int centerIdx = 32 * 65 + 32;
    ASSERT_EQ(-1.0f, iterations[centerIdx]);

    // Test period-2 bulb point (-1.0, 0.0)
    FractalConfig bulbConfig = config;
    bulbConfig.SetCenter(-1.0, 0.0);
    bulbConfig.zoom = 10.0;
    engine.Compute(bulbConfig, iterations);
    ASSERT_EQ(-1.0f, iterations[centerIdx]);

    // Test exterior point (2.0, 2.0)
    FractalConfig extConfig = config;
    extConfig.SetCenter(2.0, 2.0);
    extConfig.zoom = 10.0;
    engine.Compute(extConfig, iterations);
    ASSERT_GT(iterations[centerIdx], 0.0f);
    ASSERT_LT(iterations[centerIdx], 5.0f); // Escapes in 1-2 iterations
}

TEST_CASE(FractalEngine, Compute_SmoothVsDiscrete)
{
    FractalEngine engine;
    FractalConfig config;
    config.fractalType = FractalType::Mandelbrot;
    config.width = 50;
    config.height = 50;
    config.SetCenter(-0.75, 0.1);
    config.zoom = 10.0;
    config.maxIterations = 200;

    std::vector<float> smoothIters;
    config.smooth = true;
    engine.Compute(config, smoothIters);

    std::vector<float> discreteIters;
    config.smooth = false;
    engine.Compute(config, discreteIters);

    ASSERT_EQ(smoothIters.size(), discreteIters.size());

    // Discrete iterations must be exact integers (or -1.0f for interior), and agree with smooth classification.
    int discreteEscaped = 0;
    int smoothFractional = 0;
    for (size_t i = 0; i < discreteIters.size(); ++i)
    {
        const float d = discreteIters[i];
        const float s = smoothIters[i];
        ASSERT_TRUE(std::isfinite(d));
        ASSERT_TRUE(std::isfinite(s));
        ASSERT_EQ(d < 0.0f, s < 0.0f);
        if (d >= 0.0f)
        {
            ++discreteEscaped;
            ASSERT_NEAR(d, std::floor(d), 1e-5);
            ASSERT_LT(std::abs(s - d), 2.0f);
            if (std::abs(s - std::floor(s)) > 0.01f) ++smoothFractional;
        }
    }
    ASSERT_GT(discreteEscaped, 200);
    ASSERT_GT(smoothFractional, 200);
}

TEST_CASE(FractalEngine, Compute_BurningShip_Formula)
{
    FractalEngine engine;
    FractalConfig config;
    config.fractalType = FractalType::BurningShip;
    config.width = 41;
    config.height = 41;
    config.maxIterations = 300;
    config.smooth = true;
    const int centerIdx = 20 * 41 + 20;

    // Origin (0, 0) is inside the Burning Ship
    config.SetCenter(0.0, 0.0);
    config.zoom = 5.0;
    std::vector<float> iters;
    engine.Compute(config, iters);
    ASSERT_EQ(-1.0f, iters[centerIdx]);

    // Formula-distinguishing vertical asymmetry: (-1.75, +0.02) is inside Burning Ship's mini-ship,
    // while its mirror (-1.75, -0.02) escapes (unlike Mandelbrot, which is vertically symmetric).
    config.SetCenter(-1.75, 0.02);
    config.zoom = 50.0;
    engine.Compute(config, iters);
    ASSERT_EQ(-1.0f, iters[centerIdx]);

    config.SetCenter(-1.75, -0.02);
    config.zoom = 50.0;
    engine.Compute(config, iters);
    ASSERT_GT(iters[centerIdx], 0.0f);

    // Far exterior (3.0, 3.0) escapes quickly
    config.SetCenter(3.0, 3.0);
    config.zoom = 5.0;
    engine.Compute(config, iters);
    ASSERT_GT(iters[centerIdx], 0.0f);
    ASSERT_LT(iters[centerIdx], 5.0f);
}

TEST_CASE(FractalEngine, Compute_Tricorn_Formula)
{
    FractalEngine engine;
    FractalConfig config;
    config.fractalType = FractalType::Tricorn;
    config.width = 41;
    config.height = 41;
    config.maxIterations = 300;
    config.smooth = true;
    const int centerIdx = 20 * 41 + 20;

    // Origin (0, 0) is inside the Tricorn
    config.SetCenter(0.0, 0.0);
    config.zoom = 5.0;
    std::vector<float> iters;
    engine.Compute(config, iters);
    ASSERT_EQ(-1.0f, iters[centerIdx]);

    // Formula-distinguishing point: c = (0.35, 0.35) is interior in Mandelbrot (-1) while escaping in Tricorn (~14).
    const double logRef = ComputeDemLogRefStep(config);
    const float tricornPt = detail::EvalStandardPoint(
        FractalType::Tricorn, 0.35, 0.35, 300, false, ColoringMode::EscapeTime, InteriorColoringMode::Solid, logRef);
    const float mandelPt = detail::EvalStandardPoint(
        FractalType::Mandelbrot, 0.35, 0.35, 300, false, ColoringMode::EscapeTime, InteriorColoringMode::Solid, logRef);
    ASSERT_NE(tricornPt, mandelPt);
    ASSERT_GT(tricornPt, 0.0f);
    ASSERT_EQ(-1.0f, mandelPt);

    // Needle satellite (-1.40, 0.0) contains points inside set
    config.SetCenter(-1.40, 0.0);
    config.zoom = 100.0;
    engine.Compute(config, iters);
    bool foundInside = false;
    for (float v : iters)
    {
        if (v < 0.0f) { foundInside = true; break; }
    }
    ASSERT_TRUE(foundInside);
}

TEST_CASE(FractalEngine, Compute_Celtic_Buffalo_Cubic_Phoenix_Formulas)
{
    FractalEngine engine;
    const FractalType allEscapeTypes[] = {
        FractalType::Mandelbrot,
        FractalType::BurningShip,
        FractalType::Tricorn,
        FractalType::Celtic,
        FractalType::Buffalo,
        FractalType::CubicMultibrot,
        FractalType::Phoenix
    };

    // Every escape-time formula must produce a distinct overview iteration field from every other formula.
    std::vector<std::vector<float>> overviews;
    overviews.reserve(7);
    for (FractalType type : allEscapeTypes)
    {
        FractalConfig ov;
        ov.fractalType = type;
        ov.width = 41;
        ov.height = 41;
        ov.SetCenter(-0.25, 0.0);
        ov.zoom = 0.85;
        ov.maxIterations = 200;
        ov.smooth = true;
        std::vector<float> iters;
        engine.Compute(ov, iters);
        ASSERT_EQ(static_cast<size_t>(41 * 41), iters.size());
        for (float v : iters) ASSERT_TRUE(std::isfinite(v));
        overviews.push_back(std::move(iters));
    }
    for (size_t i = 0; i < overviews.size(); ++i)
    {
        for (size_t j = i + 1; j < overviews.size(); ++j)
        {
            size_t diffPixels = 0;
            for (size_t k = 0; k < overviews[i].size(); ++k)
            {
                if (std::abs(overviews[i][k] - overviews[j][k]) > 0.25f) ++diffPixels;
            }
            ASSERT_GT(diffPixels, overviews[i].size() / 10);
        }
    }

    // Analytic distinguishing check: c = (-1.0, 0.0) is in Mandelbrot's period-2 bulb,
    // whereas in CubicMultibrot (z^3 + c) the orbit 0 -> -1 -> -2 -> -9 escapes in 3 steps!
    const double logRef = ComputeDemLogRefStep(FractalConfig{});
    const float cubicAtNegOne = detail::EvalStandardPoint(
        FractalType::CubicMultibrot, -1.0, 0.0, 200, false, ColoringMode::EscapeTime, InteriorColoringMode::Solid, logRef);
    ASSERT_GT(cubicAtNegOne, 0.0f);
    ASSERT_LT(cubicAtNegOne, 5.0f);

    const FractalType newTypes[] = {
        FractalType::Celtic,
        FractalType::Buffalo,
        FractalType::CubicMultibrot,
        FractalType::Phoenix
    };
    const int centerIdx = 20 * 41 + 20;

    for (FractalType type : newTypes)
    {
        FractalConfig config;
        config.fractalType = type;
        config.width = 41;
        config.height = 41;
        config.maxIterations = 300;
        config.smooth = true;

        std::vector<float> iters;
        if (type == FractalType::Phoenix)
        {
            // Overview contains both interior feather basins and high-iteration plumage
            config.SetCenter(0.0, 0.0);
            config.zoom = 1.0;
            engine.Compute(config, iters);
            bool foundInteriorOrPlume = false;
            for (float v : iters)
            {
                if (v < 0.0f || v > 25.0f) { foundInteriorOrPlume = true; break; }
            }
            ASSERT_TRUE(foundInteriorOrPlume);
        }
        else
        {
            // Origin (0, 0) is inside Celtic, Buffalo, and CubicMultibrot
            config.SetCenter(0.0, 0.0);
            config.zoom = 5.0;
            engine.Compute(config, iters);
            ASSERT_EQ(-1.0f, iters[centerIdx]);
        }

        // Far exterior (3.0, 3.0) escapes quickly
        config.SetCenter(3.0, 3.0);
        config.zoom = 5.0;
        engine.Compute(config, iters);
        ASSERT_GT(iters[centerIdx], 0.0f);
        ASSERT_LT(iters[centerIdx], 5.0f);
    }
}

TEST_CASE(FractalEngine, Compute_Newton_Roots)
{
    FractalEngine engine;
    FractalConfig config;
    config.fractalType = FractalType::Newton;
    config.width = 31;
    config.height = 31;
    config.maxIterations = 100;
    config.smooth = true;
    const int centerIdx = 15 * 31 + 15;

    std::vector<float> iters;

    // Test Root 0: (1.0, 0.0) -> Point (1.1, 0.0) converges to Root 0
    config.SetCenter(1.1, 0.0);
    config.zoom = 20.0;
    engine.Compute(config, iters);
    float val0 = iters[centerIdx];
    ASSERT_GE(val0, 0.0f);
    int root0 = NewtonBasin(val0);
    ASSERT_EQ(0, root0);

    // Test Root 1: (-0.5, +0.866) -> Point (-0.5, 0.9) converges to Root 1
    config.SetCenter(-0.5, 0.9);
    config.zoom = 20.0;
    engine.Compute(config, iters);
    float val1 = iters[centerIdx];
    ASSERT_GE(val1, 0.0f);
    int root1 = NewtonBasin(val1);
    ASSERT_EQ(1, root1);

    // Test Root 2: (-0.5, -0.866) -> Point (-0.5, -0.9) converges to Root 2
    config.SetCenter(-0.5, -0.9);
    config.zoom = 20.0;
    engine.Compute(config, iters);
    float val2 = iters[centerIdx];
    ASSERT_GE(val2, 0.0f);
    int root2 = NewtonBasin(val2);
    ASSERT_EQ(2, root2);
}

TEST_CASE(FractalEngine, Compute_Newton_SingularityOrigin)
{
    FractalEngine engine;
    FractalConfig config;
    config.fractalType = FractalType::Newton;
    config.width = 41;
    config.height = 41;
    config.SetCenter(0.0, 0.0);
    config.zoom = 100.0;
    config.maxIterations = 50;

    std::vector<float> iters;
    // Odd 41x41 grid places pixel (20, 20) directly on the exact z = (0, 0) derivative singularity.
    engine.Compute(config, iters);
    ASSERT_EQ(static_cast<size_t>(41 * 41), iters.size());
    ASSERT_EQ(-1.0f, iters[20 * 41 + 20]);

    bool seenRoot[3] = { false, false, false };
    for (float v : iters)
    {
        ASSERT_TRUE(std::isfinite(v));
        if (v >= 0.0f)
        {
            const int r = NewtonBasin(v);
            ASSERT_GE(r, 0);
            ASSERT_LE(r, 2);
            seenRoot[r] = true;
        }
    }
    ASSERT_TRUE(seenRoot[0]);
    ASSERT_TRUE(seenRoot[1]);
    ASSERT_TRUE(seenRoot[2]);
}

TEST_CASE(FractalEngine, Compute_CancellationToken)
{
    FractalEngine engine;
    FractalConfig config;
    config.fractalType = FractalType::Mandelbrot;
    config.width = 200;
    config.height = 200;
    config.maxIterations = 2000;

    std::atomic<bool> cancelToken{ true };
    std::vector<float> iters(static_cast<size_t>(config.width) * config.height, -99.0f);
    std::vector<SubpixelSamples> subs{ { 0, 1.0f, { 1.0f, 2.0f, 3.0f, 4.0f } } };
    engine.Compute(config, iters, &cancelToken, &subs);

    // Pre-canceled compute must skip pixel work (leaving sentinel untouched) and clear stale subpixels.
    ASSERT_TRUE(subs.empty());
    for (float v : iters)
    {
        ASSERT_EQ(-99.0f, v);
    }
}

TEST_CASE(FractalEngine, Compute_DeepZoom_AllFractals_NoPixelation)
{
    FractalEngine engine;
    const int w = 32;
    const int h = 24;

    // 1-6. Escape-time fractals at zoom = 1e25 on deep boundary points must resolve finite, distinct pixels
    // without collapsing to constant double-precision blocks.
    struct DeepTarget { FractalType type; BigFloat cx; BigFloat cy; };
    const DeepTarget escapeTargets[] = {
        { FractalType::Mandelbrot,     BigFloat(-2.0) + BigFloat(1e-25), BigFloat(1e-25) },
        { FractalType::BurningShip,    BigFloat(-2.0) + BigFloat(1e-25), BigFloat(1e-25) },
        { FractalType::Tricorn,        BigFloat(-2.0) + BigFloat(1e-25), BigFloat(1e-25) },
        { FractalType::Celtic,         BigFloat(-2.0) + BigFloat(1e-25), BigFloat(1e-25) },
        { FractalType::Buffalo,        BigFloat(-2.0) + BigFloat(1e-25), BigFloat(1e-25) },
        { FractalType::CubicMultibrot,
          BigFloat("0.34062501931660664019439424403783088897721010254913"),
          BigFloat("1.27122987841870623913561299102106497672841432822678") }
    };
    for (const auto& t : escapeTargets)
    {
        FractalConfig config;
        config.fractalType = t.type;
        config.width = w;
        config.height = h;
        config.SetCenter(t.cx, t.cy);
        config.zoom = 1e25;
        config.maxIterations = 1000;
        config.smooth = true;

        std::vector<float> iters;
        engine.Compute(config, iters);
        ASSERT_EQ(static_cast<size_t>(w * h), iters.size());
        for (float v : iters) ASSERT_TRUE(std::isfinite(v));

        int distinctNeighbors = 0;
        const int midRow = (h / 2) * w;
        for (int px = 1; px < w; ++px)
        {
            if (iters[midRow + px] != iters[midRow + px - 1])
            {
                distinctNeighbors++;
            }
        }
        ASSERT_GT(distinctNeighbors, w / 2);
    }

    // 7. Phoenix at zoom = 1e25 on a high-detail boundary coordinate resolves finite distinct values.
    {
        FractalConfig config;
        config.fractalType = FractalType::Phoenix;
        config.width = w;
        config.height = h;
        config.SetCenter(
            BigFloat("0.56978824662990605850534770644700450865368792966507"),
            BigFloat(0.11594143));
        config.zoom = 1e25;
        config.maxIterations = 1000;
        config.smooth = true;

        std::vector<float> iters;
        engine.Compute(config, iters);
        ASSERT_EQ(static_cast<size_t>(w * h), iters.size());
        int distinctNeighbors = 0;
        const int midRow = (h / 2) * w;
        for (float v : iters) ASSERT_TRUE(std::isfinite(v));
        for (int px = 1; px < w; ++px)
        {
            if (iters[midRow + px] != iters[midRow + px - 1]) ++distinctNeighbors;
        }
        ASSERT_GT(distinctNeighbors, w / 2);
    }

    // 8. Newton's Fractal at zoom = 1e25 right at the Origin Singularity (0, 0)
    {
        FractalConfig config;
        config.fractalType = FractalType::Newton;
        config.width = w;
        config.height = h;
        config.SetCenter(0.0, 0.0);
        config.zoom = 1e25;
        config.maxIterations = 500;
        config.smooth = true;

        std::vector<float> iters;
        engine.Compute(config, iters);

        // At (0, 0) all 3 roots meet in a rosette at EVERY scale down to 1e-300!
        bool seenRoot[3] = { false, false, false };
        for (float v : iters)
        {
            ASSERT_TRUE(std::isfinite(v));
            if (v >= 0.0f)
            {
                int r = NewtonBasin(v);
                if (r >= 0 && r < 3) seenRoot[r] = true;
            }
        }
        ASSERT_TRUE(seenRoot[0]);
        ASSERT_TRUE(seenRoot[1]);
        ASSERT_TRUE(seenRoot[2]);
    }
}

TEST_CASE(FractalEngine, DeepZoomThreshold_Continuity)
{
    FractalEngine engine;
    FractalConfig config;
    config.fractalType = FractalType::Mandelbrot;
    config.width = 24;
    config.height = 18;
    config.SetCenter(-0.7436438870371587, 0.1318259042053119);
    config.zoom = 1e4;
    config.maxIterations = 250;
    config.smooth = true;

    std::vector<float> stdIters;
    engine.Compute(config, stdIters);

    std::vector<float> deepIters;
    engine.ComputeDeepZoom(config, config.hpCenterX, config.hpCenterY, deepIters);

    for (size_t i = 0; i < stdIters.size(); ++i)
    {
        ASSERT_NEAR(stdIters[i], deepIters[i], 1e-2f);
    }
}

TEST_CASE(FractalEngine, AdaptiveSubdivision_StrideAndEdgeRefinement)
{
    FractalEngine engine;
    FractalConfig baseCfg;
    baseCfg.fractalType = FractalType::Mandelbrot;
    baseCfg.width = 48;
    baseCfg.height = 36;
    baseCfg.SetCenter(-0.5, 0.0);
    baseCfg.zoom = 1.5;
    baseCfg.maxIterations = 200;
    baseCfg.smooth = true;
    baseCfg.renderStride = 1;
    baseCfg.edgeRefine = true;

    std::vector<float> fullIters;
    engine.Compute(baseCfg, fullIters);

    // 1. Stride = 2 with edgeRefine = true should match full 1x1 resolution at all interior/boundary blocks
    FractalConfig refineCfg = baseCfg;
    refineCfg.renderStride = 2;
    refineCfg.edgeRefine = true;

    std::vector<float> refineIters;
    engine.Compute(refineCfg, refineIters);
    ASSERT_EQ(fullIters.size(), refineIters.size());

    int matchingSignCount = 0;
    for (size_t i = 0; i < fullIters.size(); ++i)
    {
        ASSERT_FALSE(std::isnan(refineIters[i]));
        if ((fullIters[i] < 0.0f) == (refineIters[i] < 0.0f))
        {
            matchingSignCount++;
        }
    }
    // Nearly 100% of interior/exterior classifications match
    ASSERT_GT(matchingSignCount, static_cast<int>(fullIters.size() * 95 / 100));

    // 2. Stride = 2 and Stride = 3 with edgeRefine = false (fast animation mode) must never blend -1.0f with exterior values
    for (int stride : { 2, 3 })
    {
        FractalConfig fastCfg = baseCfg;
        fastCfg.renderStride = stride;
        fastCfg.edgeRefine = false;

        std::vector<float> fastIters;
        engine.Compute(fastCfg, fastIters);
        ASSERT_EQ(fullIters.size(), fastIters.size());

        for (float v : fastIters)
        {
            ASSERT_FALSE(std::isnan(v));
            // Must be either exact -1.0f (interior) or >= 0.0f (exterior) — never an invalid negative fraction like -0.5f
            ASSERT_TRUE(v == -1.0f || v >= 0.0f);
        }
    }
}

TEST_CASE(FractalEngine, AdaptiveSubdivision_HighIterationFilamentsRefinePerPixel)
{
    FractalEngine engine;
    FractalConfig config;
    config.width = 96;
    config.height = 72;
    config.maxIterations = 2000;
    config.SetCenter(-0.7436438870371587, 0.1318259042053119);
    config.edgeRefine = true;

    for (int stride : { 2, 3, 4 })
    {
        int steepCellsChecked = 0;
        int hiddenDetailCellsChecked = 0;
        for (double zoom : { 85000.0, 500000.0 })
        {
            config.zoom = zoom;
            config.renderStride = 1;
            std::vector<float> full;
            engine.Compute(config, full);
            config.renderStride = stride;
            std::vector<float> adaptive;
            engine.Compute(config, adaptive);

            auto sample = [&](int x, int y) { return full[static_cast<size_t>(y) * config.width + x]; };
            for (int y0 = 0; y0 < config.height - 1; y0 += stride)
            {
                const int y1 = std::min(y0 + stride, config.height - 1);
                for (int x0 = 0; x0 < config.width - 1; x0 += stride)
                {
                    const int x1 = std::min(x0 + stride, config.width - 1);
                    const float v00 = sample(x0, y0), v10 = sample(x1, y0);
                    const float v01 = sample(x0, y1), v11 = sample(x1, y1);
                    const float minV = std::min({ v00, v10, v01, v11 });
                    const float maxV = std::max({ v00, v10, v01, v11 });
                    if (minV < 100.0f) continue; // Focus on detailed high-iteration exterior cells.

                    const int xm = (x0 + x1) / 2, ym = (y0 + y1) / 2;
                    const float tx = static_cast<float>(xm - x0) / (x1 - x0);
                    const float ty = static_cast<float>(ym - y0) / (y1 - y0);
                    const float top = v00 + tx * (v10 - v00);
                    const float bot = v01 + tx * (v11 - v01);
                    const float midpointError = std::abs(sample(xm, ym) - (top + ty * (bot - top)));
                    const bool steep = maxV - minV > 1.25f * stride;
                    const bool hiddenDetail = !steep && midpointError > 0.25f;
                    if (!steep && !hiddenDetail) continue;
                    if (steep) ++steepCellsChecked;
                    else ++hiddenDetailCellsChecked;

                    // Animation must resolve these filaments as precisely as the stopped frame,
                    // including cells whose similar corner values conceal a ridge at the midpoint.
                    const int endY = (y1 == config.height - 1) ? config.height : y1;
                    const int endX = (x1 == config.width - 1) ? config.width : x1;
                    for (int y = y0; y < endY; ++y)
                        for (int x = x0; x < endX; ++x)
                            ASSERT_EQ(sample(x, y), adaptive[static_cast<size_t>(y) * config.width + x]);
                }
            }
        }
        ASSERT_GT(steepCellsChecked, 0);
        ASSERT_GT(hiddenDetailCellsChecked, 0);
    }
}

TEST_CASE(FractalEngine, DeepZoom_ReferenceOrbitCachingAndExtension)
{
    FractalEngine engine;
    FractalConfig cfg;
    cfg.fractalType = FractalType::Mandelbrot;
    cfg.width = 24;
    cfg.height = 18;
    cfg.SetCenter(
        BigFloat("-0.743643887037158704752191506114774"),
        BigFloat("0.131825904205311970493132056385139"));
    cfg.zoom = 1e16;
    cfg.maxIterations = 400;
    cfg.smooth = true;

    // First render populates the reference orbit cache
    std::vector<float> frame1;
    engine.Compute(cfg, frame1);

    // Second render at a deeper zoom on the SAME center coordinate reuses the cached 1024-bit reference orbit
    cfg.zoom = 1.25e16;
    std::vector<float> frame2Cached;
    engine.Compute(cfg, frame2Cached);

    // Compare against a fresh engine with no prior cache
    FractalEngine freshEngine;
    std::vector<float> frame2Fresh;
    freshEngine.Compute(cfg, frame2Fresh);

    ASSERT_EQ(frame2Cached.size(), frame2Fresh.size());
    for (size_t i = 0; i < frame2Cached.size(); ++i)
    {
        ASSERT_NEAR(frame2Cached[i], frame2Fresh[i], 1e-4f);
    }

    // Third render on the same center with HIGHER maxIterations incrementally extends the cached reference orbit
    cfg.zoom = 1.5e16;
    cfg.maxIterations = 600;
    std::vector<float> frame3Extended;
    engine.Compute(cfg, frame3Extended);

    FractalEngine freshEngine2;
    std::vector<float> frame3Fresh;
    freshEngine2.Compute(cfg, frame3Fresh);

    ASSERT_EQ(frame3Extended.size(), frame3Fresh.size());
    for (size_t i = 0; i < frame3Extended.size(); ++i)
    {
        ASSERT_NEAR(frame3Extended[i], frame3Fresh[i], 1e-4f);
    }

    // Directly verify DeepReferenceCache hits (same orbitVersion) on zoom-in and extends on higher maxIterations.
    DeepReferenceCache directCache;
    FractalConfig cacheCfg = cfg;
    cacheCfg.zoom = 1e16;
    cacheCfg.maxIterations = 400;
    DeepReferenceState st1{}, st2{}, st3{};
    ASSERT_TRUE(directCache.Ensure(cacheCfg, cacheCfg.hpCenterX, cacheCfg.hpCenterY, ExecutionMode::Automatic, st1));
    ASSERT_EQ(400, st1.refLen);
    cacheCfg.zoom = 1.25e16;
    ASSERT_TRUE(directCache.Ensure(cacheCfg, cacheCfg.hpCenterX, cacheCfg.hpCenterY, ExecutionMode::Automatic, st2));
    ASSERT_EQ(st1.orbitVersion, st2.orbitVersion);
    ASSERT_EQ(400, st2.refLen);
    cacheCfg.maxIterations = 600;
    ASSERT_TRUE(directCache.Ensure(cacheCfg, cacheCfg.hpCenterX, cacheCfg.hpCenterY, ExecutionMode::Automatic, st3));
    ASSERT_GE(st3.refLen, 600);
    ASSERT_GT(st3.refLen, st2.refLen);
}

TEST_CASE(FractalEngine, IterationEdge_SmoothContinuityAndNoFlicker)
{
    FractalEngine engine;

    // 1. Verify that discrete iteration edges at stride = 2 (edgeRefine = true) are 100% bit-for-bit identical to stride = 1
    {
        FractalConfig cfg1;
        cfg1.fractalType = FractalType::Mandelbrot;
        cfg1.width = 48;
        cfg1.height = 36;
        cfg1.SetCenter(-0.75, 0.12);
        cfg1.zoom = 4.0;
        cfg1.maxIterations = 150;
        cfg1.smooth = false;
        cfg1.renderStride = 1;
        cfg1.edgeRefine = true;

        FractalConfig cfg2 = cfg1;
        cfg2.renderStride = 2;
        cfg2.edgeRefine = true;

        std::vector<float> iters1;
        std::vector<float> iters2;
        engine.Compute(cfg1, iters1);
        engine.Compute(cfg2, iters2);

        ASSERT_EQ(iters1.size(), iters2.size());
        for (size_t i = 0; i < iters1.size(); ++i)
        {
            ASSERT_EQ(iters1[i], iters2[i]);
        }
    }

    // 2. Verify that smooth coloring across an integer iteration boundary has no step discontinuity
    // by checking second-difference continuity (no sudden jump compared to adjacent pixel slope)
    {
        FractalConfig scanCfg;
        scanCfg.fractalType = FractalType::Mandelbrot;
        scanCfg.width = 800;
        scanCfg.height = 1;
        scanCfg.SetCenter(-1.75, 0.15);
        scanCfg.zoom = 5.0; // Crosses iterations 3..10 smoothly from x = -2.05 to -1.45
        scanCfg.maxIterations = 200;
        scanCfg.smooth = false;

        std::vector<float> discScan;
        engine.Compute(scanCfg, discScan);

        scanCfg.smooth = true;
        std::vector<float> smoothScan;
        engine.Compute(scanCfg, smoothScan);

        int bandTransitionsChecked = 0;
        for (size_t px = 2; px + 1 < discScan.size(); ++px)
        {
            // When two adjacent pixels cross an integer iteration boundary (e.g. iter n -> iter n+1)
            if (discScan[px - 1] > 0.0f && discScan[px] > 0.0f &&
                std::abs(discScan[px] - discScan[px - 1]) == 1.0f)
            {
                const float stepAtBoundary = smoothScan[px] - smoothScan[px - 1];
                const float stepBefore = smoothScan[px - 1] - smoothScan[px - 2];
                const float jumpDiscontinuity = std::abs(stepAtBoundary - stepBefore);
                // Without post-bailout polish, jumpDiscontinuity is ~0.05-0.13 at integer iteration boundaries.
                // With post-bailout polish, jumpDiscontinuity is < 0.002.
                ASSERT_LT(jumpDiscontinuity, 0.005f);
                bandTransitionsChecked++;
            }
        }
        ASSERT_GT(bandTransitionsChecked, 2);
    }
}

TEST_CASE(FractalEngine, SingleSourceHpCenterPreservesAxisPrecision)
{
    FractalConfig cfg;
    const BigFloat baseX(-0.75);
    const BigFloat tinyDelta(1e-40);
    const BigFloat hpX = baseX + tinyDelta;
    const BigFloat hpY(0.125);
    cfg.SetCenter(hpX, hpY);

    // Updating only hpCenterY preserves high-precision hpCenterX without any double-sync clobbering.
    cfg.hpCenterY = BigFloat(0.25);
    ASSERT_TRUE(cfg.hpCenterX == hpX);
    ASSERT_FALSE((cfg.hpCenterX - baseX).IsZero());
    ASSERT_NEAR(0.25, cfg.CenterY(), 1e-15);

    // Symmetrically, updating only hpCenterX preserves high-precision hpCenterY.
    const BigFloat hpYDeep = BigFloat(0.125) + tinyDelta;
    cfg.SetCenter(baseX, hpYDeep);
    cfg.hpCenterX = BigFloat(-0.5);
    ASSERT_NEAR(-0.5, cfg.CenterX(), 1e-15);
    ASSERT_TRUE(cfg.hpCenterY == hpYDeep);
}

TEST_CASE(FractalEngine, DeepReferenceCacheInvalidateForcesRecomputation)
{
    DeepReferenceCache cache;
    FractalConfig cfg;
    cfg.width = 64;
    cfg.height = 48;
    cfg.zoom = 1e20;
    cfg.maxIterations = 300;
    cfg.SetCenter(-0.7436438870371587, 0.1318259042053119);

    DeepReferenceState s0{};
    ASSERT_TRUE(cache.Ensure(cfg, cfg.hpCenterX, cfg.hpCenterY, ExecutionMode::Automatic, s0));
    const uint64_t v0 = s0.orbitVersion;
    ASSERT_GT(v0, 0ull);
    ASSERT_GT(s0.refLen, 0);

    // Subsequent call without invalidation reuses the cached orbit version.
    DeepReferenceState s1{};
    ASSERT_TRUE(cache.Ensure(cfg, cfg.hpCenterX, cfg.hpCenterY, ExecutionMode::Automatic, s1));
    ASSERT_EQ(v0, s1.orbitVersion);

    // After Invalidate(), the next Ensure recomputes a fresh orbit with a newer version.
    cache.Invalidate();
    DeepReferenceState s2{};
    ASSERT_TRUE(cache.Ensure(cfg, cfg.hpCenterX, cfg.hpCenterY, ExecutionMode::Automatic, s2));
    ASSERT_GT(s2.orbitVersion, v0);
    ASSERT_EQ(s0.refLen, s2.refLen);
}

TEST_CASE(FractalEngine, NewtonCoarseMidpointNeverCrossesRootBasinFloor)
{
    FractalEngine engine;
    FractalConfig cfg;
    cfg.fractalType = FractalType::Newton;
    cfg.width = 64;
    cfg.height = 48;
    cfg.zoom = 1.2;
    cfg.maxIterations = 100;
    cfg.smooth = true;
    cfg.renderStride = 4;
    cfg.edgeRefine = false;
    cfg.SetCenter(0.0, 0.0);

    std::vector<float> iters;
    engine.Compute(cfg, iters);
    ASSERT_EQ(static_cast<size_t>(cfg.width * cfg.height), iters.size());

    // Every converged Newton pixel must keep a valid root basin (0, 1, or 2) with a non-negative
    // finite intra-basin iteration value after coarse-grid interpolation.
    int convergedCount = 0;
    bool seenRoot[3] = { false, false, false };
    for (float v : iters)
    {
        ASSERT_TRUE(std::isfinite(v));
        if (v < 0.0f) continue;
        ++convergedCount;
        int basin = -1;
        float intra = -1.0f;
        DecodeNewtonIteration(v, basin, intra);
        ASSERT_GE(basin, 0);
        ASSERT_LE(basin, 2);
        seenRoot[basin] = true;
        ASSERT_TRUE(std::isfinite(intra));
        ASSERT_GE(intra, 0.0f);
        ASSERT_LE(intra, static_cast<float>(cfg.maxIterations) + 1.0f);
    }
    ASSERT_GT(convergedCount, static_cast<int>(iters.size() * 90 / 100));
    ASSERT_TRUE(seenRoot[0] && seenRoot[1] && seenRoot[2]);
}

TEST_CASE(FractalEngine, DeepReferenceCacheCancelCannotLeaveMismatchedOrbit)
{
    DeepReferenceCache cache;
    FractalConfig cfg1;
    cfg1.width = 64;
    cfg1.height = 48;
    cfg1.zoom = 1e20;
    cfg1.maxIterations = 250;
    cfg1.SetCenter(-0.7436438870371587, 0.1318259042053119);

    DeepReferenceState s1{};
    ASSERT_TRUE(cache.Ensure(cfg1, cfg1.hpCenterX, cfg1.hpCenterY, ExecutionMode::Automatic, s1));

    // Attempt an Ensure at a completely different point with an already-set cancel token.
    FractalConfig cfg2 = cfg1;
    cfg2.SetCenter(-0.1, 0.65);
    std::atomic<bool> cancel{ true };
    DeepReferenceState s2{};
    ASSERT_FALSE(cache.Ensure(cfg2, cfg2.hpCenterX, cfg2.hpCenterY, ExecutionMode::Automatic, s2, &cancel));

    // Re-running cfg1 without cancel must recompute a valid matching orbit rather than reusing corrupted state.
    DeepReferenceState s3{};
    ASSERT_TRUE(cache.Ensure(cfg1, cfg1.hpCenterX, cfg1.hpCenterY, ExecutionMode::Automatic, s3));
    ASSERT_GT(s3.refLen, 0);
    ASSERT_NEAR(cfg1.CenterX(), s3.refCxDouble, 1e-12);
    ASSERT_NEAR(cfg1.CenterY(), s3.refCyDouble, 1e-12);
}

TEST_CASE(FractalEngine, ColoringModes_StripeAndOrbitTrapsProduceDistinctFinitePotentialsAcrossPaths)
{
    FractalEngine engine(ExecutionMode::Automatic);
    const auto modes = GetAllColoringModes();
    ASSERT_EQ(static_cast<size_t>(6), modes.size());

    auto verifyAllModesDistinct = [&](FractalConfig baseCfg)
    {
        std::vector<std::vector<float>> outputs;
        outputs.reserve(modes.size());
        for (ColoringMode mode : modes)
        {
            FractalConfig cfg = baseCfg;
            cfg.coloringMode = mode;
            std::vector<float> iters;
            engine.Compute(cfg, iters);
            ASSERT_EQ(static_cast<size_t>(cfg.width) * static_cast<size_t>(cfg.height), iters.size());

            int escaped = 0;
            for (float v : iters)
            {
                ASSERT_TRUE(std::isfinite(v));
                if (v >= 0.0f) ++escaped;
            }
            ASSERT_GT(escaped, 0);
            outputs.push_back(std::move(iters));
        }

        // Every coloring mode must produce distinct exterior values while keeping interior (-1) consistent
        // for the orbit trap modes (indices 2..4, which share the same bailout as EscapeTime).
        for (size_t i = 0; i < modes.size(); ++i)
        {
            for (size_t j = i + 1; j < modes.size(); ++j)
            {
                ASSERT_FALSE(outputs[i] == outputs[j]);
            }
        }
        for (size_t m = 2; m <= 4; ++m)
        {
            for (size_t k = 0; k < outputs[0].size(); ++k)
            {
                ASSERT_EQ(outputs[0][k] < 0.0f, outputs[m][k] < 0.0f);
            }
        }
    };

    // 1. Standard Mandelbrot (contains both interior and exterior pixels)
    {
        FractalConfig cfg;
        cfg.width = 48;
        cfg.height = 36;
        cfg.SetCenter(-0.75, 0.0);
        cfg.zoom = 1.0;
        cfg.maxIterations = 200;
        verifyAllModesDistinct(cfg);
    }

    // 2. Julia set (Mandelbrot Julia)
    {
        FractalConfig cfg;
        cfg.width = 48;
        cfg.height = 36;
        cfg.juliaSet = true;
        cfg.juliaX = BigFloat(-0.75);
        cfg.juliaY = BigFloat(0.11);
        cfg.SetCenter(0.0, 0.0);
        cfg.zoom = 1.0;
        cfg.maxIterations = 200;
        verifyAllModesDistinct(cfg);
    }

    // 3. Deep-zoom perturbation (zoom >= DeepZoomThreshold)
    {
        FractalConfig cfg;
        cfg.width = 32;
        cfg.height = 24;
        cfg.SetCenter(BigFloat("-0.75"), BigFloat("0.1"));
        cfg.zoom = 1e14;
        cfg.maxIterations = 400;
        verifyAllModesDistinct(cfg);
    }

    // 4. Newton multi-basin encoding remains untouched regardless of coloringMode.
    {
        FractalConfig n0;
        n0.fractalType = FractalType::Newton;
        n0.width = 32;
        n0.height = 24;
        n0.SetCenter(0.0, 0.0);
        n0.zoom = 1.0;
        n0.maxIterations = 128;

        FractalConfig n1 = n0;
        n1.coloringMode = ColoringMode::OrbitTrapCross;

        std::vector<float> out0, out1;
        engine.Compute(n0, out0);
        engine.Compute(n1, out1);
        ASSERT_TRUE(out0 == out1);
    }
}

TEST_CASE(FractalEngine, NewtonBasinEncoding_SymmetricPrecisionAcrossAllRoots)
{
    ASSERT_EQ(-1, NewtonBasin(-1.0f));
    ASSERT_EQ(-1.0f, DecodeNewtonSteps(-1.0f));

    // All 3 roots must round-trip with identical 21-bit fractional precision (zero Root 1/2 quantization loss).
    const float testIters[] = { 0.0f, 0.12345f, 3.75f, 42.125f, 1000.5f, 500000.25f, 2000000.0f };
    for (float iter : testIters)
    {
        float decoded[3]{};
        for (int root = 0; root < 3; ++root)
        {
            const float enc = EncodeNewtonIteration(root, iter);
            ASSERT_GE(enc, 1.0f);
            ASSERT_TRUE(std::isfinite(enc));
            int outRoot = -1;
            float outIter = -1.0f;
            DecodeNewtonIteration(enc, outRoot, outIter);
            ASSERT_EQ(root, outRoot);
            ASSERT_EQ(root, NewtonBasin(enc));
            ASSERT_EQ(outIter, DecodeNewtonSteps(enc));
            const float tol = std::max(1e-5f, iter * 1e-5f);
            ASSERT_NEAR(iter, outIter, tol);
            decoded[root] = outIter;
        }
        // Decoded step value must be bit-identical across Root 0, Root 1, and Root 2.
        ASSERT_EQ(std::bit_cast<uint32_t>(decoded[0]), std::bit_cast<uint32_t>(decoded[1]));
        ASSERT_EQ(std::bit_cast<uint32_t>(decoded[0]), std::bit_cast<uint32_t>(decoded[2]));
    }

    // Non-finite inputs must decode safely as unconverged interior (-1, -1.0f).
    for (float bad : { std::numeric_limits<float>::quiet_NaN(),
                       std::numeric_limits<float>::infinity(),
                       -std::numeric_limits<float>::infinity() })
    {
        ASSERT_EQ(-1, NewtonBasin(bad));
        ASSERT_EQ(-1.0f, DecodeNewtonSteps(bad));
        int outRoot = 123;
        float outIter = 123.0f;
        DecodeNewtonIteration(bad, outRoot, outIter);
        ASSERT_EQ(-1, outRoot);
        ASSERT_EQ(-1.0f, outIter);
    }
}

TEST_CASE(FractalEngine, Compute_Newton_DeepZoomNearOriginAndBoundary)
{
    FractalEngine engine(ExecutionMode::Automatic);

    // 1. Deep Newton centered on (0, 0) at zoom = 1e40 (previously suffered |Z|^8 underflow),
    //    zoom = 1e80 (mid-range scaling), and zoom = 1e165 (where Z_1 = 1/(3*Z_0^2) ~ 1e330 overflows IEEE double -> CpuComplexExp).
    for (auto [zoom, maxIter] : std::vector<std::pair<double, int>>{ { 1e40, 700 }, { 1e80, 1200 }, { 1e165, 2500 } })
    {
        FractalConfig cfg;
        cfg.fractalType = FractalType::Newton;
        cfg.width = 24;
        cfg.height = 18;
        cfg.SetCenter(0.0, 0.0);
        cfg.zoom = zoom;
        cfg.maxIterations = maxIter;
        cfg.smooth = true;

        std::vector<float> iters;
        engine.Compute(cfg, iters);
        ASSERT_EQ(static_cast<size_t>(cfg.width * cfg.height), iters.size());

        bool seenRoot[3]{ false, false, false };
        for (float v : iters)
        {
            ASSERT_TRUE(std::isfinite(v));
            if (v >= 0.0f)
            {
                const int r = NewtonBasin(v);
                ASSERT_GE(r, 0);
                ASSERT_LE(r, 2);
                seenRoot[r] = true;
            }
        }
        ASSERT_TRUE(seenRoot[0]);
        ASSERT_TRUE(seenRoot[1]);
        ASSERT_TRUE(seenRoot[2]);
    }

    // 2. Deep Newton away from origin at exact pre-image of singularity z1 = 0: z0 = -2^(-1/3) at zoom = 1e40.
    //    Since z1 maps a tiny neighborhood of -2^(-1/3) linearly onto a neighborhood of 0, all 3 root basins appear.
    {
        FractalConfig cfg;
        cfg.fractalType = FractalType::Newton;
        cfg.width = 24;
        cfg.height = 18;
        cfg.SetCenter(BigFloat("-0.79370052598409973737585281963615413019574666394993"), BigFloat(0.0));
        cfg.zoom = 1e40;
        cfg.maxIterations = 700; // |z2| ~ 1e80 requires ~455 contraction steps (2/3)^k to converge to the 3 roots
        cfg.smooth = true;

        std::vector<float> iters;
        engine.Compute(cfg, iters);
        int converged = 0;
        bool seenRoot[3]{ false, false, false };
        for (float v : iters)
        {
            ASSERT_TRUE(std::isfinite(v));
            if (v >= 0.0f)
            {
                int r = -1;
                float s = 0.0f;
                DecodeNewtonIteration(v, r, s);
                ASSERT_GE(r, 0);
                ASSERT_LE(r, 2);
                seenRoot[r] = true;
                ++converged;
            }
        }
        ASSERT_GT(converged, static_cast<int>(iters.size() / 2));
        ASSERT_TRUE(seenRoot[0]);
        ASSERT_TRUE(seenRoot[1]);
        ASSERT_TRUE(seenRoot[2]);
    }
}

TEST_CASE(FractalEngine, Compute_DeepZoom_AllEscapeFractalsUltraDeepCpuAndScaledRebase)
{
    // 1. ShouldRebaseScaled must work accurately below 1e-150 (where dx^2 underflows double to 0).
    ASSERT_TRUE(detail::ShouldRebaseScaled(-1e-170, 0.0, 1e-170, 0.0));
    ASSERT_FALSE(detail::ShouldRebaseScaled(1e-170, 0.0, 1e-170, 0.0));
    ASSERT_FALSE(detail::ShouldRebaseScaled(1e-100, 0.0, 1e-170, 0.0));
    ASSERT_FALSE(detail::ShouldRebaseScaled(0.5, 0.5, 0.0, 0.0));

    FractalEngine engine(ExecutionMode::Automatic);

    // 2. Deep-zoom coverage at zoom = 1e16 for Celtic, Buffalo, CubicMultibrot, and Phoenix on boundary points
    //    (must produce finite, non-constant values with escaped pixels).
    struct DeepScene { FractalType type; BigFloat cx; BigFloat cy; bool requireDistinct; };
    const DeepScene scenes[] = {
        { FractalType::Celtic,         BigFloat(-2.0) + BigFloat(1e-16), BigFloat(1e-16), true },
        { FractalType::Buffalo,        BigFloat(-2.0) + BigFloat(1e-16), BigFloat(1e-16), true },
        { FractalType::CubicMultibrot,
          BigFloat("0.34062501931660664019439424403783088897721010254913"),
          BigFloat("1.27122987841870623913561299102106497672841432822678"), true },
        { FractalType::Phoenix,
          BigFloat("0.56978824662990605850534770644700450865368792966507"),
          BigFloat(0.11594143), true }
    };
    for (const auto& s : scenes)
    {
        FractalConfig cfg;
        cfg.fractalType = s.type;
        cfg.width = 24;
        cfg.height = 18;
        cfg.SetCenter(s.cx, s.cy);
        cfg.zoom = 1e16;
        cfg.maxIterations = 900;
        cfg.smooth = true;

        std::vector<float> iters;
        engine.Compute(cfg, iters);
        ASSERT_EQ(static_cast<size_t>(cfg.width * cfg.height), iters.size());
        float minEsc = 1e30f;
        float maxEsc = -1e30f;
        int escCount = 0;
        for (float v : iters)
        {
            ASSERT_TRUE(std::isfinite(v));
            if (v >= 0.0f)
            {
                ++escCount;
                minEsc = std::min(minEsc, v);
                maxEsc = std::max(maxEsc, v);
            }
        }
        ASSERT_GT(escCount, 10);
        ASSERT_GT(maxEsc - minEsc, 0.05f);
    }

    // 3. Ultra-deep CPU perturbation (step < 1e-280 -> CpuComplexExp) across all 7 escape-time fractals.
    //    The 5 fractals sharing the exact rational Misiurewicz tip (-2, 0) must resolve distinct pixels at 1e295;
    //    CubicMultibrot and Phoenix also execute the CpuComplexExp path cleanly with finite output.
    const DeepScene ultraScenes[] = {
        { FractalType::Mandelbrot,     BigFloat(-2.0) + BigFloat::FromMantExp(1.0, -980), BigFloat::FromMantExp(1.0, -980), true },
        { FractalType::BurningShip,    BigFloat(-2.0) + BigFloat::FromMantExp(1.0, -980), BigFloat::FromMantExp(1.0, -980), true },
        { FractalType::Tricorn,        BigFloat(-2.0) + BigFloat::FromMantExp(1.0, -980), BigFloat::FromMantExp(1.0, -980), true },
        { FractalType::Celtic,         BigFloat(-2.0) + BigFloat::FromMantExp(1.0, -980), BigFloat::FromMantExp(1.0, -980), true },
        { FractalType::Buffalo,        BigFloat(-2.0) + BigFloat::FromMantExp(1.0, -980), BigFloat::FromMantExp(1.0, -980), true },
        { FractalType::CubicMultibrot,
          BigFloat("0.34062501931660664019439424403783088897721010254913"),
          BigFloat("1.27122987841870623913561299102106497672841432822678"), false },
        { FractalType::Phoenix,
          BigFloat("0.56978824662990605850534770644700450865368792966507"),
          BigFloat(0.11594143), false }
    };
    for (const auto& us : ultraScenes)
    {
        FractalConfig cfg;
        cfg.fractalType = us.type;
        cfg.width = 16;
        cfg.height = 12;
        cfg.SetCenter(us.cx, us.cy);
        cfg.zoom = 1e295;
        cfg.maxIterations = 1200;
        cfg.smooth = true;

        std::vector<float> iters;
        engine.Compute(cfg, iters);
        ASSERT_EQ(static_cast<size_t>(cfg.width * cfg.height), iters.size());
        float first = iters.front();
        bool hasDistinct = false;
        for (float v : iters)
        {
            ASSERT_TRUE(std::isfinite(v));
            if (v != first) hasDistinct = true;
        }
        if (us.requireDistinct)
        {
            ASSERT_TRUE(hasDistinct);
        }
    }

    // 4. Ultra-deep CPU Julia (step < 1e-290 -> FromMantExp pixel offsets + extended-exponent path) at zoom = 1e295.
    //    For c = (-2, 0), z = (2, 0) is an exact repelling fixed point with multiplier 4, so nearby escaping pixels
    //    escape around ~490 iterations with rich variation across the 1e295 viewport.
    {
        FractalConfig cfg;
        cfg.fractalType = FractalType::Mandelbrot;
        cfg.juliaSet = true;
        cfg.juliaX = BigFloat(-2.0);
        cfg.juliaY = BigFloat(0.0);
        cfg.SetCenter(BigFloat(2.0), BigFloat(0.0));
        cfg.width = 24;
        cfg.height = 18;
        cfg.zoom = 1e295;
        cfg.maxIterations = 800;
        cfg.smooth = true;

        std::vector<float> iters;
        engine.Compute(cfg, iters);
        ASSERT_EQ(static_cast<size_t>(cfg.width * cfg.height), iters.size());
        int escCount = 0;
        float minEsc = 1e30f;
        float maxEsc = -1e30f;
        for (float v : iters)
        {
            ASSERT_TRUE(std::isfinite(v));
            if (v >= 0.0f)
            {
                ++escCount;
                minEsc = std::min(minEsc, v);
                maxEsc = std::max(maxEsc, v);
            }
        }
        ASSERT_GT(escCount, 20);
        ASSERT_GT(maxEsc - minEsc, 0.1f);
    }
}

TEST_CASE(FractalEngine, StandardAndDeepInteriorStripCertifiersMatchScalarBitExact)
{
    FractalEngine scalar(ExecutionMode::Scalar);
    FractalEngine automatic(ExecutionMode::Automatic);

    // 1. Standard Mandelbrot spanning main cardioid + period-2 bulb + exterior filaments (triggers standard strip certifier on x64 & ARM64).
    {
        FractalConfig cfg;
        cfg.fractalType = FractalType::Mandelbrot;
        cfg.width = 128;
        cfg.height = 64;
        cfg.SetCenter(-0.5, 0.0);
        cfg.zoom = 1.2;
        cfg.maxIterations = 256;
        cfg.smooth = true;

        std::vector<float> expected, actual;
        scalar.Compute(cfg, expected);
        automatic.Compute(cfg, actual);
        ASSERT_EQ(expected.size(), actual.size());
        int interiorCount = 0;
        for (size_t i = 0; i < expected.size(); ++i)
        {
            if (expected[i] < 0.0f) ++interiorCount;
            ASSERT_EQ(std::bit_cast<uint32_t>(expected[i]), std::bit_cast<uint32_t>(actual[i]));
        }
        ASSERT_GT(interiorCount, 500);
    }

    // 2. Deep Mandelbrot inside period-3 nucleus + boundary (triggers deep interior strip certifier on x64 & ARM64).
    {
        FractalConfig cfg;
        cfg.fractalType = FractalType::Mandelbrot;
        cfg.width = 128;
        cfg.height = 48;
        cfg.SetCenter(BigFloat("-0.12256116687665361997524555186"), BigFloat("0.74486176661974423659317042860"));
        cfg.zoom = 1e16;
        cfg.maxIterations = 400;
        cfg.smooth = true;

        std::vector<float> expected, actual;
        scalar.Compute(cfg, expected);
        automatic.Compute(cfg, actual);
        ASSERT_EQ(expected.size(), actual.size());
        int interiorCount = 0;
        for (size_t i = 0; i < expected.size(); ++i)
        {
            if (expected[i] < 0.0f) ++interiorCount;
            ASSERT_EQ(std::bit_cast<uint32_t>(expected[i]), std::bit_cast<uint32_t>(actual[i]));
        }
        ASSERT_GT(interiorCount, 500);
    }
}

TEST_CASE(FractalCatalog, DescriptorTables_CompletenessAndAliasUniqueness)
{
    // 1. FractalDescriptor table covers every FractalType with unique CLI & Julia aliases.
    const auto& fractalDescs = GetAllFractalDescriptors();
    const auto& allTypes = GetAllFractalTypes();
    ASSERT_EQ(fractalDescs.size(), allTypes.size());

    std::set<std::string> seenFractalAliases;
    for (size_t i = 0; i < fractalDescs.size(); ++i)
    {
        const auto& d = fractalDescs[i];
        ASSERT_TRUE(d.type == allTypes[i]);
        ASSERT_TRUE(GetFractalDescriptor(d.type).type == d.type);
        ASSERT_TRUE(d.displayName != nullptr && d.displayName[0] != L'\0');
        ASSERT_GT(d.degree, 1.0);
        ASSERT_NEAR(1.0 / std::log(d.degree), d.invLnDegree, 1e-12);
        ASSERT_FALSE(d.cliAliases.empty());
        for (const char* alias : d.cliAliases)
        {
            ASSERT_TRUE(alias != nullptr && alias[0] != '\0');
            ASSERT_TRUE(seenFractalAliases.insert(alias).second);
            FractalType parsed{};
            std::optional<bool> impliedJulia = true; // Must be cleared on non-Julia alias match
            ASSERT_TRUE(TryParseFractalType(alias, parsed, impliedJulia));
            ASSERT_TRUE(parsed == d.type);
            ASSERT_FALSE(impliedJulia.has_value());
        }
        if (d.supportsJulia)
        {
            ASSERT_TRUE(d.juliaDisplayName != nullptr && d.juliaDisplayName[0] != L'\0');
            ASSERT_FALSE(d.juliaAliases.empty());
            for (const char* jAlias : d.juliaAliases)
            {
                ASSERT_TRUE(jAlias != nullptr && jAlias[0] != '\0');
                ASSERT_TRUE(seenFractalAliases.insert(jAlias).second);
                FractalType parsed{};
                std::optional<bool> impliedJulia;
                ASSERT_TRUE(TryParseFractalType(jAlias, parsed, impliedJulia));
                ASSERT_TRUE(parsed == d.type);
                ASSERT_TRUE(impliedJulia.has_value() && *impliedJulia);
            }
        }
    }

    // 2. ColoringModeDescriptor table covers every ColoringMode with unique aliases.
    const auto& coloringDescs = GetAllColoringModeDescriptors();
    const auto allModes = GetAllColoringModes();
    ASSERT_EQ(coloringDescs.size(), allModes.size());
    std::set<std::string> seenColoringAliases;
    for (size_t i = 0; i < coloringDescs.size(); ++i)
    {
        const auto& d = coloringDescs[i];
        ASSERT_TRUE(d.mode == allModes[i]);
        ASSERT_TRUE(GetColoringModeDescriptor(d.mode).mode == d.mode);
        ASSERT_TRUE(d.displayName != nullptr && d.displayName[0] != L'\0');
        ASSERT_FALSE(d.cliAliases.empty());
        for (const char* alias : d.cliAliases)
        {
            ASSERT_TRUE(alias != nullptr && alias[0] != '\0');
            ASSERT_TRUE(seenColoringAliases.insert(alias).second);
            ColoringMode parsed{};
            ASSERT_TRUE(detail::TryParseColoringMode(alias, parsed));
            ASSERT_TRUE(parsed == d.mode);
        }
    }

    // 2b. InteriorColoringModeDescriptor table covers every InteriorColoringMode with unique aliases.
    const auto& interiorDescs = GetAllInteriorColoringModeDescriptors();
    const auto allInteriorModes = GetAllInteriorColoringModes();
    ASSERT_EQ(interiorDescs.size(), allInteriorModes.size());
    ASSERT_EQ(static_cast<size_t>(4), allInteriorModes.size());
    std::set<std::string> seenInteriorAliases;
    for (size_t i = 0; i < interiorDescs.size(); ++i)
    {
        const auto& d = interiorDescs[i];
        ASSERT_TRUE(d.mode == allInteriorModes[i]);
        ASSERT_TRUE(GetInteriorColoringModeDescriptor(d.mode).mode == d.mode);
        ASSERT_TRUE(d.displayName != nullptr && d.displayName[0] != L'\0');
        ASSERT_FALSE(d.cliAliases.empty());
        for (const char* alias : d.cliAliases)
        {
            ASSERT_TRUE(alias != nullptr && alias[0] != '\0');
            ASSERT_TRUE(seenInteriorAliases.insert(alias).second);
            InteriorColoringMode parsed{};
            ASSERT_TRUE(detail::TryParseInteriorColoringMode(alias, parsed));
            ASSERT_TRUE(parsed == d.mode);
        }
    }

    // 3. PresetThemeDescriptor table covers all non-Custom presets plus Custom, with unique aliases.
    const auto& presetDescs = GetAllPresetThemeDescriptors();
    const auto& allPresets = GetAllPresets();
    ASSERT_EQ(allPresets.size() + 1u, presetDescs.size());
    std::set<std::string> seenPresetAliases;
    for (const auto& d : presetDescs)
    {
        ASSERT_TRUE(GetPresetThemeDescriptor(d.preset).preset == d.preset);
        ASSERT_TRUE(d.displayName != nullptr && d.displayName[0] != L'\0');
        if (d.preset == PresetTheme::Custom) continue;
        ASSERT_TRUE(d.stopsFn != nullptr);
        ASSERT_GE(d.stopsFn().size(), 2u);
        ASSERT_FALSE(d.cliAliases.empty());
        for (const char* alias : d.cliAliases)
        {
            ASSERT_TRUE(alias != nullptr && alias[0] != '\0');
            ASSERT_TRUE(seenPresetAliases.insert(alias).second);
            PresetTheme parsed{};
            ASSERT_TRUE(detail::TryParsePresetTheme(alias, parsed));
            ASSERT_TRUE(parsed == d.preset);
        }
    }
}

TEST_CASE(FractalEngine, DistanceEstimate_MonotonicMultiFractalDeepZoomAndResolutionIndependent)
{
    FractalEngine engine(ExecutionMode::Automatic);

    // 1. Strict monotonicity approaching Mandelbrot cardioid cusp (c = 0.25 + eps) and antenna (c = -2.0 - eps).
    {
        FractalConfig refCfg;
        refCfg.zoom = 1.0;
        const double logRef = ComputeDemLogRefStep(refCfg);

        float prevCusp = -1.0f;
        for (double eps : { 0.5, 0.1, 0.01, 0.001 })
        {
            const float v = detail::EvalStandardPoint(
                FractalType::Mandelbrot, 0.25 + eps, 0.0, 1000, true,
                ColoringMode::DistanceEstimate, InteriorColoringMode::Solid, logRef);
            ASSERT_TRUE(std::isfinite(v));
            ASSERT_GE(v, 0.0f);
            if (prevCusp >= 0.0f) ASSERT_GT(v, prevCusp);
            prevCusp = v;
        }

        float prevAntenna = -1.0f;
        for (double eps : { 0.5, 0.1, 0.01, 0.001 })
        {
            const float v = detail::EvalStandardPoint(
                FractalType::Mandelbrot, -2.0 - eps, 0.0, 1000, true,
                ColoringMode::DistanceEstimate, InteriorColoringMode::Solid, logRef);
            ASSERT_TRUE(std::isfinite(v));
            ASSERT_GE(v, 0.0f);
            if (prevAntenna >= 0.0f) ASSERT_GT(v, prevAntenna);
            prevAntenna = v;
        }
    }

    // 2. All 7 escape-time fractals produce finite, non-degenerate DEM potentials with strong contrast.
    for (FractalType type : { FractalType::Mandelbrot, FractalType::BurningShip, FractalType::Tricorn,
                              FractalType::Celtic, FractalType::Buffalo, FractalType::CubicMultibrot,
                              FractalType::Phoenix })
    {
        FractalConfig cfg;
        cfg.fractalType = type;
        cfg.width = 48;
        cfg.height = 36;
        cfg.SetCenter(-0.4, 0.0);
        cfg.zoom = 0.85;
        cfg.maxIterations = 250;
        cfg.coloringMode = ColoringMode::DistanceEstimate;

        std::vector<float> iters;
        engine.Compute(cfg, iters);
        ASSERT_EQ(static_cast<size_t>(cfg.width * cfg.height), iters.size());

        float minEsc = std::numeric_limits<float>::infinity();
        float maxEsc = -1.0f;
        int escaped = 0;
        for (float v : iters)
        {
            ASSERT_TRUE(std::isfinite(v));
            if (v >= 0.0f)
            {
                ++escaped;
                minEsc = std::min(minEsc, v);
                maxEsc = std::max(maxEsc, v);
            }
        }
        ASSERT_GT(escaped, 20);
        ASSERT_GT(maxEsc - minEsc, 1.0f);
    }

    // 3. Resolution independence: canonical-1024px scale ensures identical DEM potential at width 33 vs 99 vs 15360.
    {
        FractalConfig smallCfg;
        smallCfg.width = 33;
        smallCfg.height = 25;
        smallCfg.SetCenter(-0.745, 0.132);
        smallCfg.zoom = 150.0;
        smallCfg.maxIterations = 400;
        smallCfg.coloringMode = ColoringMode::DistanceEstimate;

        FractalConfig largeCfg = smallCfg;
        largeCfg.width = 99;
        largeCfg.height = 75;

        FractalConfig sixteenK = smallCfg;
        sixteenK.width = 15360;
        sixteenK.height = 8640;

        ASSERT_NEAR(ComputeDemLogRefStep(smallCfg), ComputeDemLogRefStep(largeCfg), 1e-12);
        ASSERT_NEAR(ComputeDemLogRefStep(smallCfg), ComputeDemLogRefStep(sixteenK), 1e-12);

        std::vector<float> smallIters, largeIters;
        engine.Compute(smallCfg, smallIters);
        engine.Compute(largeCfg, largeIters);
        const float smallCenter = smallIters[static_cast<size_t>(smallCfg.height / 2) * smallCfg.width + (smallCfg.width / 2)];
        const float largeCenter = largeIters[static_cast<size_t>(largeCfg.height / 2) * largeCfg.width + (largeCfg.width / 2)];
        ASSERT_GE(smallCenter, 0.0f);
        ASSERT_NEAR(smallCenter, largeCenter, 1e-4f);
    }

    // 4. Continuity across DeepZoomThreshold (shallow vs deep double perturbation) and ultra-deep useDeepExpCpu (1e285).
    {
        const BigFloat cx("-0.75");
        const BigFloat cy("0.1");

        FractalConfig shallowCfg;
        shallowCfg.width = 25;
        shallowCfg.height = 19;
        shallowCfg.SetCenter(cx, cy);
        shallowCfg.zoom = 9.99e10; // Just below DeepZoomThreshold
        shallowCfg.maxIterations = 600;
        shallowCfg.coloringMode = ColoringMode::DistanceEstimate;

        FractalConfig deepCfg = shallowCfg;
        deepCfg.zoom = 1.001e11; // Just above DeepZoomThreshold (perturbation)

        std::vector<float> shallowIters, deepIters;
        engine.Compute(shallowCfg, shallowIters);
        engine.Compute(deepCfg, deepIters);
        int bothEscaped = 0;
        double absPhaseDiffSum = 0.0;
        for (size_t i = 0; i < shallowIters.size(); ++i)
        {
            ASSERT_TRUE(std::isfinite(shallowIters[i]));
            ASSERT_TRUE(std::isfinite(deepIters[i]));
            if (shallowIters[i] >= 0.0f && deepIters[i] >= 0.0f)
            {
                ++bothEscaped;
                const double p0 = ColorTheme::MapIterationToPhase(shallowIters[i], 1.0f);
                const double p1 = ColorTheme::MapIterationToPhase(deepIters[i], 1.0f);
                absPhaseDiffSum += std::abs(p0 - p1);
            }
        }
        ASSERT_GT(bothEscaped, 50);
        ASSERT_LT(absPhaseDiffSum / static_cast<double>(bothEscaped), 0.15);

        // Deep perturbation at zoom = 1e14 and ultra-deep CpuComplexExp at zoom = 1e285.
        for (double z : { 1e14, 1e285 })
        {
            FractalConfig ultraCfg;
            ultraCfg.width = 24;
            ultraCfg.height = 18;
            if (z < 1e20)
            {
                ultraCfg.SetCenter(
                    BigFloat(-2.0) + BigFloat(1e-14),
                    BigFloat(1e-14));
            }
            else
            {
                ultraCfg.SetCenter(
                    BigFloat(-2.0) + BigFloat::FromMantExp(1.0, -948),
                    BigFloat::FromMantExp(1.0, -948));
            }
            ultraCfg.zoom = z;
            ultraCfg.maxIterations = (z < 1e20) ? 600 : 1200;
            ultraCfg.coloringMode = ColoringMode::DistanceEstimate;

            std::vector<float> iters;
            engine.Compute(ultraCfg, iters);
            int escCount = 0;
            float minEsc = 1e30f;
            float maxEsc = -1e30f;
            for (float v : iters)
            {
                ASSERT_TRUE(std::isfinite(v));
                if (v >= 0.0f)
                {
                    ++escCount;
                    minEsc = std::min(minEsc, v);
                    maxEsc = std::max(maxEsc, v);
                }
            }
            ASSERT_GT(escCount, 10);
            ASSERT_GT(maxEsc, 0.01f);
            ASSERT_GT(maxEsc - minEsc, 0.05f);
        }
    }
}

TEST_CASE(FractalEngine, InteriorColoring_AtomDomainMinOrbitInteriorDistanceAndNewtonInvariance)
{
    FractalEngine engine(ExecutionMode::Automatic);
    const double logRef = ComputeDemLogRefStep(FractalConfig{});

    // 1. Solid interior emits -1.0f (not colored interior).
    for (auto [cx, cy] : std::array<std::pair<double, double>, 3>{{ { 0.0, 0.0 }, { -1.0, 0.0 }, { -0.12, 0.74 } }})
    {
        const float v = detail::EvalStandardPoint(
            FractalType::Mandelbrot, cx, cy, 300, true,
            ColoringMode::EscapeTime, InteriorColoringMode::Solid, logRef);
        ASSERT_EQ(-1.0f, v);
        ASSERT_TRUE(IsSolidInterior(v));
        ASSERT_FALSE(IsColoredInterior(v));
    }

    // 2. AtomDomain distinguishes main cardioid (p=1), period-2 bulb (p=2), and period-3 bulb (p=3).
    {
        const float v1 = detail::EvalStandardPoint(
            FractalType::Mandelbrot, 0.0, 0.0, 300, true,
            ColoringMode::EscapeTime, InteriorColoringMode::AtomDomain, logRef);
        const float v2 = detail::EvalStandardPoint(
            FractalType::Mandelbrot, -1.0, 0.0, 300, true,
            ColoringMode::EscapeTime, InteriorColoringMode::AtomDomain, logRef);
        const float v3 = detail::EvalStandardPoint(
            FractalType::Mandelbrot, -0.12, 0.74, 300, true,
            ColoringMode::EscapeTime, InteriorColoringMode::AtomDomain, logRef);
        ASSERT_TRUE(IsColoredInterior(v1));
        ASSERT_TRUE(IsColoredInterior(v2));
        ASSERT_TRUE(IsColoredInterior(v3));

        const float p1 = DecodeInteriorPotential(v1);
        const float p2 = DecodeInteriorPotential(v2);
        const float p3 = DecodeInteriorPotential(v3);
        ASSERT_NEAR(static_cast<float>(1.2 * std::log(2.0)), p1, 1e-4f);
        ASSERT_NEAR(static_cast<float>(1.2 * std::log(3.0)), p2, 1e-4f);
        ASSERT_NEAR(static_cast<float>(1.2 * std::log(4.0)), p3, 1e-4f);
        ASSERT_LT(p1, p2);
        ASSERT_LT(p2, p3);
    }

    // 3. MinOrbit peaks at bulb nuclei (larger phase = smaller min|z|) and decreases toward bulb rims.
    {
        const float nearCenter = detail::EvalStandardPoint(
            FractalType::Mandelbrot, 0.001, 0.0, 300, true,
            ColoringMode::EscapeTime, InteriorColoringMode::MinOrbit, logRef);
        const float midBulb = detail::EvalStandardPoint(
            FractalType::Mandelbrot, 0.12, 0.0, 300, true,
            ColoringMode::EscapeTime, InteriorColoringMode::MinOrbit, logRef);
        const float nearRim = detail::EvalStandardPoint(
            FractalType::Mandelbrot, 0.23, 0.0, 300, true,
            ColoringMode::EscapeTime, InteriorColoringMode::MinOrbit, logRef);
        ASSERT_TRUE(IsColoredInterior(nearCenter));
        ASSERT_TRUE(IsColoredInterior(midBulb));
        ASSERT_TRUE(IsColoredInterior(nearRim));
        ASSERT_GT(DecodeInteriorPotential(nearCenter), DecodeInteriorPotential(midBulb));
        ASSERT_GT(DecodeInteriorPotential(midBulb), DecodeInteriorPotential(nearRim));
    }

    // 4. InteriorDistance has smallest phase at bulb centers (|mu| ~ 0) and climbs toward bulb boundaries (|mu| -> 1).
    {
        const float centerCardioid = detail::EvalStandardPoint(
            FractalType::Mandelbrot, 0.0, 0.0, 400, true,
            ColoringMode::EscapeTime, InteriorColoringMode::InteriorDistance, logRef);
        const float midCardioid = detail::EvalStandardPoint(
            FractalType::Mandelbrot, 0.15, 0.0, 400, true,
            ColoringMode::EscapeTime, InteriorColoringMode::InteriorDistance, logRef);
        const float rimCardioid = detail::EvalStandardPoint(
            FractalType::Mandelbrot, 0.24, 0.0, 400, true,
            ColoringMode::EscapeTime, InteriorColoringMode::InteriorDistance, logRef);
        ASSERT_TRUE(IsColoredInterior(centerCardioid));
        ASSERT_TRUE(IsColoredInterior(midCardioid));
        ASSERT_TRUE(IsColoredInterior(rimCardioid));
        ASSERT_LT(DecodeInteriorPotential(centerCardioid), DecodeInteriorPotential(midCardioid));
        ASSERT_LT(DecodeInteriorPotential(midCardioid), DecodeInteriorPotential(rimCardioid));

        // Period-2 bulb: c = -1 is superattracting (|mu| = 0), c = -0.80 approaches the neck (|mu| -> 1).
        const float centerP2 = detail::EvalStandardPoint(
            FractalType::Mandelbrot, -1.0, 0.0, 400, true,
            ColoringMode::EscapeTime, InteriorColoringMode::InteriorDistance, logRef);
        const float rimP2 = detail::EvalStandardPoint(
            FractalType::Mandelbrot, -0.78, 0.0, 400, true,
            ColoringMode::EscapeTime, InteriorColoringMode::InteriorDistance, logRef);
        ASSERT_TRUE(IsColoredInterior(centerP2));
        ASSERT_TRUE(IsColoredInterior(rimP2));
        ASSERT_LT(DecodeInteriorPotential(centerP2), DecodeInteriorPotential(rimP2));
    }

    // 5. All 7 escape-time fractals + deep-zoom perturbation (1e14 & 1e285) produce valid, non-trivial colored interiors.
    for (InteriorColoringMode imode : { InteriorColoringMode::AtomDomain,
                                        InteriorColoringMode::MinOrbit,
                                        InteriorColoringMode::InteriorDistance })
    {
        for (FractalType type : { FractalType::Mandelbrot, FractalType::BurningShip, FractalType::Tricorn,
                                  FractalType::Celtic, FractalType::Buffalo, FractalType::CubicMultibrot,
                                  FractalType::Phoenix })
        {
            FractalConfig cfg;
            cfg.fractalType = type;
            cfg.width = 32;
            cfg.height = 24;
            cfg.SetCenter(-0.25, 0.0);
            cfg.zoom = 0.9;
            cfg.maxIterations = 200;
            cfg.interiorColoringMode = imode;

            std::vector<float> iters;
            engine.Compute(cfg, iters);
            int coloredInt = 0;
            float minPot = 1e30f;
            float maxPot = -1e30f;
            for (float v : iters)
            {
                ASSERT_TRUE(std::isfinite(v));
                ASSERT_FALSE(IsSolidInterior(v));
                if (IsColoredInterior(v))
                {
                    ++coloredInt;
                    const float p = DecodeInteriorPotential(v);
                    minPot = std::min(minPot, p);
                    maxPot = std::max(maxPot, p);
                }
            }
            ASSERT_GT(coloredInt, 10);
            ASSERT_GT(maxPot - minPot, 0.05f);
        }

        // Deep-zoom perturbation inside main cardioid (1e14 and ultra-deep 1e285 useDeepExpCpu)
        // must match EvalStandardPoint at (-0.125, 0.05), rejecting stubbed constants.
        const float expectedCenter = detail::EvalStandardPoint(
            FractalType::Mandelbrot, -0.125, 0.05, 120, true,
            ColoringMode::EscapeTime, imode, logRef);
        ASSERT_TRUE(IsColoredInterior(expectedCenter));
        const float expectedPot = DecodeInteriorPotential(expectedCenter);
        ASSERT_GT(expectedPot, 0.05f);

        for (double z : { 1e14, 1e285 })
        {
            FractalConfig deepInt;
            deepInt.width = 16;
            deepInt.height = 12;
            deepInt.SetCenter(BigFloat("-0.125"), BigFloat("0.05"));
            deepInt.zoom = z;
            deepInt.maxIterations = 120;
            deepInt.interiorColoringMode = imode;

            std::vector<float> iters;
            engine.Compute(deepInt, iters);
            ASSERT_EQ(static_cast<size_t>(deepInt.width * deepInt.height), iters.size());
            for (float v : iters)
            {
                ASSERT_TRUE(std::isfinite(v));
                ASSERT_TRUE(IsColoredInterior(v));
                ASSERT_NEAR(expectedPot, DecodeInteriorPotential(v), 0.05f);
            }
        }
    }

    // 5b. Deep perturbation samples z_{maxIter} (including maxIterations = 1), matching EvalStandardPoint.
    {
        FractalConfig oneIter;
        oneIter.width = 8;
        oneIter.height = 6;
        oneIter.SetCenter(BigFloat("-0.1"), BigFloat("0.0"));
        oneIter.zoom = 1e14;
        oneIter.maxIterations = 1;
        oneIter.interiorColoringMode = InteriorColoringMode::MinOrbit;

        std::vector<float> iters;
        engine.Compute(oneIter, iters);
        ASSERT_EQ(static_cast<size_t>(48), iters.size());
        const float expected = detail::EvalStandardPoint(
            FractalType::Mandelbrot, -0.1, 0.0, 1, true,
            ColoringMode::EscapeTime, InteriorColoringMode::MinOrbit, logRef);
        ASSERT_GT(DecodeInteriorPotential(expected), 1.0f);
        ASSERT_NEAR(DecodeInteriorPotential(expected), DecodeInteriorPotential(iters[24]), 1e-3f);
    }

    // 6. Newton multi-basin encoding remains bit-identical regardless of DEM or interior coloring mode.
    {
        FractalConfig n0;
        n0.fractalType = FractalType::Newton;
        n0.width = 32;
        n0.height = 24;
        n0.SetCenter(0.0, 0.0);
        n0.zoom = 1.0;
        n0.maxIterations = 128;

        FractalConfig n1 = n0;
        n1.coloringMode = ColoringMode::DistanceEstimate;
        n1.interiorColoringMode = InteriorColoringMode::InteriorDistance;

        std::vector<float> out0, out1;
        engine.Compute(n0, out0);
        engine.Compute(n1, out1);
        ASSERT_TRUE(out0 == out1);
    }
}

TEST_CASE(FractalFormulas, DiffAbsAndDemDerivativeTrackerAccuracyAndRescaling)
{
    // 1. DiffAbs(A, a) == |A + a| - |A| without catastrophic cancellation for tiny |a| << |A|.
    ASSERT_NEAR(1e-25, detail::DiffAbs(1.0, 1e-25), 1e-39);
    ASSERT_NEAR(-1e-25, detail::DiffAbs(-1.0, 1e-25), 1e-39);
    ASSERT_NEAR(-1e-25, detail::DiffAbs(1.0, -1e-25), 1e-39);
    ASSERT_NEAR(1e-25, detail::DiffAbs(-1.0, -1e-25), 1e-39);
    // Sign-crossing cases where A and A + a have opposite signs: |1 + (-2.5)| - |1| = 1.5 - 1 = 0.5.
    ASSERT_NEAR(0.5, detail::DiffAbs(1.0, -2.5), 1e-15);
    ASSERT_NEAR(0.5, detail::DiffAbs(-1.0, 2.5), 1e-15);

    // 2. DemDerivativeTracker real-Jacobian formulas match finite-difference Jacobian for BurningShip, Tricorn, Celtic, Buffalo.
    const double zr = -0.6, zi = 0.4;
    const double eps = 1e-7;
    auto stepMap = [](FractalType type, double x, double y, double& ox, double& oy)
    {
        const double x2 = x * x, y2 = y * y;
        switch (type)
        {
        case FractalType::BurningShip: ox = x2 - y2; oy = -2.0 * std::abs(x * y); break;
        case FractalType::Tricorn:     ox = x2 - y2; oy = -2.0 * x * y; break;
        case FractalType::Celtic:      ox = std::abs(x2 - y2); oy = 2.0 * x * y; break;
        case FractalType::Buffalo:     ox = std::abs(x2 - y2); oy = -2.0 * std::abs(x * y); break;
        default: ox = x2 - y2; oy = 2.0 * x * y; break;
        }
    };
    for (FractalType type : { FractalType::BurningShip, FractalType::Tricorn, FractalType::Celtic, FractalType::Buffalo })
    {
        ASSERT_TRUE(detail::UsesRealJacobianForDem(type));
        detail::DemDerivativeTracker tracker;
        tracker.Reset(type, true); // Julia mode initializes J = I so 1 step gives exact local Jacobian Df(z)
        tracker.Step(type, zr, zi);

        double fxP = 0, fyP = 0, fxM = 0, fyM = 0;
        stepMap(type, zr + eps, zi, fxP, fyP);
        stepMap(type, zr - eps, zi, fxM, fyM);
        const double fdJxx = (fxP - fxM) / (2.0 * eps);
        const double fdJyx = (fyP - fyM) / (2.0 * eps);

        stepMap(type, zr, zi + eps, fxP, fyP);
        stepMap(type, zr, zi - eps, fxM, fyM);
        const double fdJxy = (fxP - fxM) / (2.0 * eps);
        const double fdJyy = (fyP - fyM) / (2.0 * eps);

        ASSERT_NEAR(fdJxx, tracker.jxx, 1e-6);
        ASSERT_NEAR(fdJxy, tracker.jxy, 1e-6);
        ASSERT_NEAR(fdJyx, tracker.jyx, 1e-6);
        ASSERT_NEAR(fdJyy, tracker.jyy, 1e-6);
    }

    // 3. RescaleComplex & RescaleJacobian prevent overflow (>1e100 -> dzExp += 256) and underflow (<1e-100 -> dzExp -= 256).
    {
        detail::DemDerivativeTracker t;
        t.Reset(FractalType::Mandelbrot, true);
        t.dzr = 1e120;
        t.RescaleComplex(false);
        ASSERT_EQ(256, t.dzExp);
        ASSERT_LT(t.dzr, 1e60);
        ASSERT_GT(t.dzr, 1e30);

        t.dzr = 1e-120;
        t.RescaleComplex(false);
        ASSERT_EQ(0, t.dzExp);
        ASSERT_GT(t.dzr, 1e-60);
    }
    {
        detail::DemDerivativeTracker tj;
        tj.Reset(FractalType::BurningShip, true);
        tj.jxx = 1e120;
        tj.RescaleJacobian();
        ASSERT_EQ(256, tj.dzExp);
        ASSERT_LT(tj.jxx, 1e60);

        tj.jxx = 1e-120;
        tj.jyy = 0.0;
        tj.RescaleJacobian();
        ASSERT_EQ(0, tj.dzExp);
        ASSERT_GT(tj.jxx, 1e-60);
    }
}
