#include "pch.h"
#include "TestHarness.h"
#include "FractalEngine.h"
#include "PaletteSettings.h"
#include "FramePresentation.h"
#include "RenderPass.h"

using namespace Fractal;

TEST_CASE(SubpixelSampling, CenterValuesArePreservedAndQuarterPixelsMatchAFullGrid)
{
    for (auto type : GetAllFractalTypes())
        for (bool deep : { false, true })
        for (bool smooth : { false, true })
        {
            FractalConfig config;
            config.fractalType = type;
            config.smooth = smooth;
            config.width = 32; config.height = 24; config.maxIterations = 400;
            if (deep)
            {
                config.zoom = 1e25;
                config.SetCenter(type == FractalType::Newton ? BigFloat() : BigFloat(-2.0) + BigFloat(1e-25), BigFloat(1e-25));
            }
            FractalEngine engine;
            std::vector<float> centers, baseline, high;
            std::vector<SubpixelSamples> samples;
            engine.Compute(config, centers, nullptr, &samples);
            engine.Compute(config, baseline);
            ASSERT_TRUE(centers == baseline);
            auto doubled = config;
            doubled.width *= 2; doubled.height *= 2;
            engine.Compute(doubled, high);
            size_t previous = 0;
            for (size_t i = 0; i < samples.size(); ++i)
            {
                const auto& sample = samples[i];
                ASSERT_LT(sample.pixelIndex, centers.size());
                if (i > 0) ASSERT_GT(sample.pixelIndex, previous);
                previous = sample.pixelIndex;
                ASSERT_GT(sample.weight, 0.0f);
                ASSERT_LE(sample.weight, 1.0f);
                const int x = sample.pixelIndex % config.width, y = sample.pixelIndex / config.width;
                for (int s = 0; s < 4; ++s)
                {
                    const auto expected = high[static_cast<size_t>(y * 2 + s / 2) * doubled.width + x * 2 + s % 2];
                    if (type == FractalType::Newton)
                    {
                        int expRoot = -1, actRoot = -1;
                        float expIter = -1.0f, actIter = -1.0f;
                        DecodeNewtonIteration(expected, expRoot, expIter);
                        DecodeNewtonIteration(sample.iterations[s], actRoot, actIter);
                        ASSERT_EQ(expRoot, actRoot);
                        ASSERT_NEAR(expIter, actIter, 0.002f);
                    }
                    else
                    {
                        ASSERT_NEAR(expected, sample.iterations[s], 0.001f);
                    }
                }
            }
            if (!deep || type == FractalType::Mandelbrot || type == FractalType::BurningShip ||
                type == FractalType::Tricorn || type == FractalType::Newton)
            {
                ASSERT_FALSE(samples.empty());
            }
        }
}

TEST_CASE(SubpixelSampling, FlatRegionsSkipExtraSamplesAndCancellationClearsOldSamples)
{
    FractalEngine engine;
    FractalConfig config;
    config.width = 32; config.height = 24; config.zoom = 100000;
    std::vector<float> centers;
    std::vector<SubpixelSamples> samples(3);
    config.SetCenter(0.0, 0.0);
    engine.Compute(config, centers, nullptr, &samples);
    ASSERT_TRUE(samples.empty());
    config.SetCenter(20.0, 20.0);
    engine.Compute(config, centers, nullptr, &samples);
    ASSERT_TRUE(samples.empty());
    samples.resize(3);
    std::atomic<bool> cancel{ true };
    engine.Compute(config, centers, &cancel, &samples);
    ASSERT_TRUE(samples.empty());
    samples.resize(3);
    config.width = 0;
    engine.Compute(config, centers, nullptr, &samples);
    ASSERT_TRUE(samples.empty());
}

TEST_CASE(SubpixelSampling, RepeatedFramesUseIdenticalMasksAndExactSamples)
{
    FractalEngine engine;
    FractalConfig config;
    config.width = 65; config.height = 49; config.renderStride = 2;
    config.SetCenter(-0.7436438870371587, 0.1318259042053119);
    config.zoom = 85000; config.maxIterations = 1500;
    std::vector<float> a, b;
    std::vector<SubpixelSamples> first, second;
    engine.Compute(config, a, nullptr, &first);
    engine.Compute(config, b, nullptr, &second);
    ASSERT_TRUE(a == b);
    ASSERT_EQ(first.size(), second.size());
    ASSERT_FALSE(first.empty());
    for (size_t i = 0; i < first.size(); ++i)
    {
        ASSERT_EQ(first[i].pixelIndex, second[i].pixelIndex);
        ASSERT_EQ(first[i].weight, second[i].weight);
        ASSERT_TRUE(first[i].iterations == second[i].iterations);
    }
}

TEST_CASE(SubpixelSampling, InteriorCoverageIsAveragedAfterColoringInLinearLight)
{
    PaletteSettings pal{};
    pal.theme.SetStops({ {0.0f,255,255,255}, {1.0f,255,255,255} });
    std::vector<float> centers{ -1.0f };
    std::vector<SubpixelSamples> samples{ {0, 1.0f, {-1.0f,-1.0f,-1.0f,1000.0f}} };
    uint32_t color;
    pal.theme.Recolor(centers, &color, 1, pal, RecolorContext{ FractalType::Mandelbrot, 1, &samples });
    // One quarter white coverage encodes to sRGB 137, rather than a dark gamma-space average.
    ASSERT_EQ(0xFF898989u, color);
    samples[0].weight = 0.5f;
    pal.theme.Recolor(centers, &color, 1, pal, RecolorContext{ FractalType::Mandelbrot, 1, &samples });
    ASSERT_EQ(0xFF636363u, color);
    samples[0].pixelIndex = 1; // A stale/out-of-range sparse entry cannot overwrite another pixel.
    pal.theme.Recolor(centers, &color, 1, pal, RecolorContext{ FractalType::Mandelbrot, 1, &samples });
    ASSERT_EQ(0xFF000000u, color);
}

TEST_CASE(SubpixelSampling, NewtonBasinsAndLivePaletteSettingsAreColoredIndependently)
{
    ColorTheme theme(PresetTheme::Inferno);
    std::vector<float> centers{ -1.0f };
    std::vector<SubpixelSamples> samples{ {0, 1.0f, {
        -1.0f,
        EncodeNewtonIteration(0, 0.0f),
        EncodeNewtonIteration(1, 0.0f),
        EncodeNewtonIteration(2, 0.0f)
    }} };
    auto decode = [](double s) { s /= 255.0; return s <= 0.04045 ? s / 12.92 : std::pow((s + 0.055) / 1.055, 2.4); };
    for (float phase : { 0.0f, 0.25f })
        for (bool invert : { false, true })
        {
            PaletteSettings pal{};
            pal.theme = theme;
            pal.frequency = 2.0f;
            pal.phaseOffset = phase;
            pal.invert = invert;
            pal.interiorColor = 0xFF102030;
            uint32_t actual;
            theme.Recolor(centers, &actual, 1, pal, RecolorContext{ FractalType::Newton, 1, &samples });
            uint32_t individual[4];
            for (int s = 0; s < 4; ++s)
                theme.Recolor(std::vector<float>{samples[0].iterations[s]}, &individual[s], 1,
                    pal, RecolorContext{ FractalType::Newton, 1 });
            for (int c = 0; c < 3; ++c)
            {
                double linear = 0.0;
                for (auto color : individual) linear += decode((color >> (8 * c)) & 255) * 0.25;
                double encoded = linear <= 0.0031308 ? linear * 12.92 : 1.055 * std::pow(linear, 1.0 / 2.4) - 0.055;
                ASSERT_NEAR(encoded * 255.0, (actual >> (8 * c)) & 255, 1.0);
            }
        }
}

TEST_CASE(SubpixelSampling, FourSamplesReduceCameraAlignedSubpixelColorVariation)
{
    double baselineError = 0.0, refinedError = 0.0;
    for (double zoom : { 85000.0, 500000.0 })
    {
        FractalConfig view;
        view.width = 256; view.height = 192; view.zoom = zoom; view.maxIterations = 2000; view.renderStride = 2;
        view.SetCenter(-0.7436438870371587, 0.1318259042053119);
        auto next = view;
        next.SetCenter(view.CenterX() + 0.25 * 3.0 / zoom / view.width, view.CenterY());
        FractalEngine engine;
        PaletteSettings pal{};
        std::vector<uint32_t> oldBase, oldRefined;
        for (int f = 0; f < 2; ++f)
        {
            const auto& config = f == 0 ? view : next;
            std::vector<float> centers;
            std::vector<SubpixelSamples> samples;
            engine.Compute(config, centers, nullptr, &samples);
            std::vector<uint32_t> base(centers.size()), refined(centers.size());
            pal.theme.Recolor(centers, base.data(), base.size(), pal, RecolorContext{ config.fractalType, config.width });
            pal.theme.Recolor(centers, refined.data(), refined.size(), pal, RecolorContext{ config.fractalType, config.width, &samples });
            if (f == 0) { oldBase = std::move(base); oldRefined = std::move(refined); continue; }
            const auto alignedBase = SnapshotViewport(reinterpret_cast<const uint8_t*>(oldBase.data()), view, next);
            const auto alignedRefined = SnapshotViewport(reinterpret_cast<const uint8_t*>(oldRefined.data()), view, next);
            const auto* newBase = reinterpret_cast<const uint8_t*>(base.data());
            const auto* newRefined = reinterpret_cast<const uint8_t*>(refined.data());
            for (int y = 3; y < view.height - 3; ++y)
                for (int x = 3; x < view.width - 3; ++x)
                    for (int c = 0; c < 3; ++c)
                    {
                        const size_t i = (static_cast<size_t>(y) * view.width + x) * 4 + c;
                        baselineError += std::abs(static_cast<int>(alignedBase[i]) - newBase[i]);
                        refinedError += std::abs(static_cast<int>(alignedRefined[i]) - newRefined[i]);
                    }
        }
    }
    ASSERT_LT(refinedError, baselineError * 0.90);
}

TEST_CASE(SubpixelSampling, ColoredInteriorCoarsePassAndBoundarySubpixelMask)
{
    FractalEngine engine(ExecutionMode::Automatic);

    // 1. Coarse-stride interactive drag (renderStride = 2) with InteriorDistance:
    //    Case 1b must fill colored interior cells smoothly without solid (-1.0f) artifacts
    //    and closely match the exact renderStride = 1 gradient.
    {
        FractalConfig cfg;
        cfg.width = 49;
        cfg.height = 37;
        cfg.renderStride = 2;
        cfg.SetCenter(-0.15, 0.0); // Inside main cardioid
        cfg.zoom = 12.0;
        cfg.maxIterations = 250;
        cfg.interiorColoringMode = InteriorColoringMode::InteriorDistance;

        FractalConfig exactCfg = cfg;
        exactCfg.renderStride = 1;

        std::vector<float> iters, exactIters;
        std::vector<SubpixelSamples> subs;
        engine.Compute(cfg, iters, nullptr, &subs);
        engine.Compute(exactCfg, exactIters);
        ASSERT_EQ(static_cast<size_t>(cfg.width * cfg.height), iters.size());
        ASSERT_EQ(iters.size(), exactIters.size());

        float minPot = 1e30f;
        float maxPot = -1e30f;
        for (size_t i = 0; i < iters.size(); ++i)
        {
            const float v = iters[i];
            ASSERT_TRUE(std::isfinite(v));
            ASSERT_TRUE(IsColoredInterior(v));
            ASSERT_FALSE(IsSolidInterior(v));
            const float p = DecodeInteriorPotential(v);
            minPot = std::min(minPot, p);
            maxPot = std::max(maxPot, p);
            ASSERT_NEAR(DecodeInteriorPotential(exactIters[i]), p, 0.08f);
        }
        ASSERT_GT(maxPot - minPot, 0.05f);
        for (const auto& s : subs)
        {
            ASSERT_LT(s.pixelIndex, iters.size());
            for (float sv : s.iterations)
            {
                ASSERT_TRUE(std::isfinite(sv));
                ASSERT_TRUE(IsColoredInterior(sv));
            }
        }
    }

    // 2. BuildSubpixelMask detects sharp interior discontinuities (e.g., AtomDomain period-1 vs period-2
    //    neck at c = -0.75) as well as coastline boundaries.
    {
        constexpr int W = 12, H = 12;
        std::vector<float> field(W * H);
        const float p1 = EncodeInteriorPotential(0.0);
        const float p2 = EncodeInteriorPotential(0.95); // Sharp jump (> 0.04) across bulb neck
        for (int y = 0; y < H; ++y)
        {
            for (int x = 0; x < W; ++x)
            {
                field[static_cast<size_t>(y) * W + x] = (x < W / 2) ? p1 : p2;
            }
        }
        std::vector<float> weights;
        std::vector<SubpixelSamples> subSamples;
        ASSERT_TRUE(detail::BuildSubpixelMask(W, H, true, FractalType::Mandelbrot, field, weights, subSamples, nullptr));
        ASSERT_FALSE(subSamples.empty());
        ASSERT_GT(weights[static_cast<size_t>(H / 2) * W + (W / 2 - 1)], 0.0f);
        ASSERT_GT(weights[static_cast<size_t>(H / 2) * W + (W / 2)], 0.0f);
        // Deep inside each uniform half should remain un-marked.
        ASSERT_EQ(0.0f, weights[static_cast<size_t>(H / 2) * W + 1]);
        ASSERT_EQ(0.0f, weights[static_cast<size_t>(H / 2) * W + (W - 2)]);
    }
}

