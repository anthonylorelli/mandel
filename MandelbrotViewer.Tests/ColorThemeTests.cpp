#include "pch.h"
#include "TestHarness.h"
#include "PaletteSettings.h"
#include "FractalFormulas.h"
#include "MandelbrotEngine.h"
#include <limits>

using namespace Mandelbrot;

TEST_CASE(ColorTheme, Presets_CountAndNames)
{
    const auto& presets = GetAllPresets();
    ASSERT_GE(static_cast<int>(presets.size()), 8);

    for (auto preset : presets)
    {
        std::wstring name = GetPresetName(preset);
        ASSERT_FALSE(name.empty());
    }
}

TEST_CASE(ColorTheme, Presets_GradientStopsIntegrity)
{
    for (auto preset : GetAllPresets())
    {
        const auto stops = GetPresetStops(preset);
        ASSERT_GE(static_cast<int>(stops.size()), 2);

        float prevPos = -0.01f;
        for (const auto& stop : stops)
        {
            ASSERT_GE(stop.position, 0.0f);
            ASSERT_LE(stop.position, 1.0f);
            ASSERT_GE(stop.position, prevPos);
            prevPos = stop.position;
        }

        // First stop should be at or near 0.0; last stop at or near 1.0
        ASSERT_NEAR(0.0f, stops.front().position, 0.05f);
        ASSERT_NEAR(1.0f, stops.back().position, 0.05f);
    }
}

TEST_CASE(ColorTheme, Lut_Generation)
{
    ColorTheme theme(PresetTheme::ElectricBlue);
    const auto& lut = theme.Lut();

    ASSERT_EQ(ColorTheme::LUT_SIZE, lut.size());

    // All colors must have fully opaque alpha (0xFF in the upper 8 bits)
    for (uint32_t color : lut)
    {
        uint32_t alpha = (color >> 24) & 0xFF;
        ASSERT_EQ(0xFFu, alpha);
    }
}

TEST_CASE(ColorTheme, CustomStops_AddRemoveUpdate)
{
    ColorTheme theme(PresetTheme::Monochrome);
    size_t initialStops = theme.Stops().size();

    // Add stop
    theme.AddStop(0.5f, 255, 0, 128);
    ASSERT_EQ(initialStops + 1, theme.Stops().size());
    ASSERT_EQ(static_cast<int>(PresetTheme::Custom), static_cast<int>(theme.CurrentPreset()));

    // Update stop
    size_t lastIdx = theme.Stops().size() - 1;
    theme.UpdateStop(lastIdx, 0.5f, 100, 200, 50);
    ASSERT_EQ(100, theme.Stops()[lastIdx].r);
    ASSERT_EQ(200, theme.Stops()[lastIdx].g);
    ASSERT_EQ(50, theme.Stops()[lastIdx].b);

    // Remove stop
    theme.RemoveStop(lastIdx);
    ASSERT_EQ(initialStops, theme.Stops().size());

    // Should not allow removing below 2 stops
    while (theme.Stops().size() > 2)
    {
        theme.RemoveStop(theme.Stops().size() - 1);
    }
    ASSERT_EQ(static_cast<size_t>(2), theme.Stops().size());
    theme.RemoveStop(0); // Attempt to remove below 2
    ASSERT_EQ(static_cast<size_t>(2), theme.Stops().size());
}

TEST_CASE(ColorTheme, Recolor_InteriorPoints)
{
    PaletteSettings pal{};
    pal.theme.SetPreset(PresetTheme::ElectricBlue);
    pal.interiorColor = 0xFF123456;
    std::vector<float> iterBuffer = { -1.0f, -1.0f, -1.0f };
    std::vector<uint32_t> pixels(3, 0);

    pal.theme.Recolor(iterBuffer, pixels.data(), pixels.size(), pal);

    for (uint32_t p : pixels)
    {
        ASSERT_EQ(pal.interiorColor, p);
    }
}

TEST_CASE(ColorTheme, Recolor_CyclicLUT)
{
    PaletteSettings pal{};
    pal.theme.SetPreset(PresetTheme::ElectricBlue);
    std::vector<float> iterBuffer = { 0.25f, 5.33f, 12.7f };
    std::vector<uint32_t> pixelsA(3, 0);
    std::vector<uint32_t> pixelsB(3, 0);

    // Baseline coloring
    pal.theme.Recolor(iterBuffer, pixelsA.data(), pixelsA.size(), pal);

    // Phase shifted coloring should produce different colors
    PaletteSettings shifted = pal;
    shifted.phaseOffset = 0.5f;
    pal.theme.Recolor(iterBuffer, pixelsB.data(), pixelsB.size(), shifted);

    ASSERT_NE(pixelsA[0], pixelsB[0]);

    // Inverted coloring should also differ
    std::vector<uint32_t> pixelsInv(3, 0);
    PaletteSettings inverted = pal;
    inverted.invert = true;
    pal.theme.Recolor(iterBuffer, pixelsInv.data(), pixelsInv.size(), inverted);
    ASSERT_NE(pixelsA[0], pixelsInv[0]);
}

TEST_CASE(ColorTheme, Recolor_NewtonMultiBasin)
{
    PaletteSettings pal{};
    pal.theme.SetPreset(PresetTheme::Inferno);

    // 3 points corresponding to Root 0, Root 1, and Root 2 with iteration 10
    float root0Point = EncodeNewtonIteration(0, 10.0f);
    float root1Point = EncodeNewtonIteration(1, 10.0f);
    float root2Point = EncodeNewtonIteration(2, 10.0f);

    std::vector<float> iterBuffer = { root0Point, root1Point, root2Point };
    std::vector<uint32_t> pixels(3, 0);

    pal.theme.Recolor(iterBuffer, pixels.data(), pixels.size(), pal, RecolorContext{ FractalType::Newton });

    // All 3 root points must receive different colors because they map to different 1/3 sectors
    ASSERT_NE(pixels[0], pixels[1]);
    ASSERT_NE(pixels[1], pixels[2]);
    ASSERT_NE(pixels[0], pixels[2]);
}

TEST_CASE(ColorTheme, GeneratePreview_SizeAndContent)
{
    ColorTheme theme(PresetTheme::SunsetGlow);
    const size_t width = 256;
    std::vector<uint32_t> preview(width, 0);

    theme.GeneratePreview(preview.data(), width);

    // Preview should be fully populated with non-zero opaque pixels
    for (uint32_t p : preview)
    {
        uint32_t alpha = (p >> 24) & 0xFF;
        ASSERT_EQ(0xFFu, alpha);
    }

    // Start of preview should differ from end of preview
    ASSERT_NE(preview.front(), preview.back());
}

TEST_CASE(ColorTheme, GeneratePreview_SinglePixelAndEmpty)
{
    ColorTheme theme(PresetTheme::SunsetGlow);
    uint32_t pixel = 0;
    theme.GeneratePreview(&pixel, 1);
    ASSERT_EQ(theme.Lut().front(), pixel);
    theme.GeneratePreview(&pixel, 0);
    theme.GeneratePreview(nullptr, 1);
    ASSERT_EQ(theme.Lut().front(), pixel);
}

TEST_CASE(ColorTheme, Recolor_HorizontalNeighborsStayWithinRows)
{
    PaletteSettings pal{};
    pal.theme.SetPreset(PresetTheme::Monochrome);
    // Each row has a flat plateau at both ends. Only the unrelated next row's first
    // pixel differs at the scanline seam, so it must not blur the preceding pixel.
    for (int width : { 1, 8, 11 })
    {
        std::vector<float> iterations(64 * width, 10.0f);
        for (size_t i = 0; i < iterations.size(); ++i)
        {
            if (i % static_cast<size_t>(width) < static_cast<size_t>(width / 2)) iterations[i] = 10000.0f;
        }
        std::vector<uint32_t> pixels(iterations.size());
        pal.theme.Recolor(iterations, pixels.data(), pixels.size(), pal,
            RecolorContext{ FractalType::Mandelbrot, width });
        std::vector<float> flat{ 10.0f };
        uint32_t expected = 0;
        pal.theme.Recolor(flat, &expected, 1, pal);
        for (size_t i = width - 1; i < pixels.size(); i += width)
        {
            ASSERT_EQ(expected, pixels[i]);
        }
    }
}

TEST_CASE(ColorTheme, Recolor_PartialFinalRowDoesNotWrapLeft)
{
    PaletteSettings pal{};
    pal.theme.SetPreset(PresetTheme::Inferno);
    std::vector<float> iterations(65, 12.0f);
    iterations[63] = 10000.0f;
    std::vector<uint32_t> pixels(iterations.size());
    pal.theme.Recolor(iterations, pixels.data(), pixels.size(), pal,
        RecolorContext{ FractalType::Mandelbrot, 8 });
    uint32_t expected = 0;
    pal.theme.Recolor(std::vector<float>{ 12.0f }, &expected, 1, pal);
    ASSERT_EQ(expected, pixels.back());
}

TEST_CASE(ColorTheme, HighIteration_LogCompressionAndAntiAliasing)
{
    // 1. Logarithmic compression: +50 iterations at iter=2000 must advance palette phase by a small fraction
    // of a cycle (< 0.05) instead of 50 full cycles, and doubling at high iterations must be scale-invariant.
    const float phase2000 = ColorTheme::MapIterationToPhase(2000.0f, 1.0f);
    const float phase2050 = ColorTheme::MapIterationToPhase(2050.0f, 1.0f);
    ASSERT_LT(phase2050 - phase2000, 0.05f);

    const float span1000To2000 = ColorTheme::MapIterationToPhase(2000.0f, 1.0f) - ColorTheme::MapIterationToPhase(1000.0f, 1.0f);
    const float span5000To10000 = ColorTheme::MapIterationToPhase(10000.0f, 1.0f) - ColorTheme::MapIterationToPhase(5000.0f, 1.0f);
    ASSERT_NEAR(span1000To2000, span5000To10000, 0.015f);

    // 2. Band-limited anti-aliasing: when adjacent pixels have extreme iteration jumps (above Nyquist),
    // Recolor damps the high-frequency oscillation toward the palette mean rather than producing raw static.
    PaletteSettings pal{};
    pal.theme.SetPreset(PresetTheme::Monochrome); // Black (0) at 0.0/1.0, White (240) at 0.5, mean ~ 120
    std::vector<float> noisyIters(64, 100.0f);
    for (size_t i = 0; i < noisyIters.size(); ++i)
    {
        noisyIters[i] = (i % 2 == 0) ? 100.0f : 5000.0f;
    }

    std::vector<uint32_t> pixels(64, 0);
    pal.theme.Recolor(noisyIters, pixels.data(), pixels.size(), pal,
        RecolorContext{ FractalType::Mandelbrot, 8 });

    const int r0 = static_cast<int>((pixels[0] >> 16) & 0xFF);
    const int r1 = static_cast<int>((pixels[1] >> 16) & 0xFF);
    // Both high-gradient pixels should be damped into the mid-tone range (neither pure 0 nor pure 240)
    ASSERT_GT(r0, 40);
    ASSERT_LT(r0, 200);
    ASSERT_GT(r1, 40);
    ASSERT_LT(r1, 200);
}

TEST_CASE(ColorTheme, CustomStops_SanitizeNaNAndOutOfRangePositions)
{
    ColorTheme theme(PresetTheme::Monochrome);
    const float nanVal = std::numeric_limits<float>::quiet_NaN();

    theme.SetStops({
        { nanVal, 10, 20, 30 },
        { -0.5f, 40, 50, 60 },
        { 2.5f, 200, 210, 220 }
    });
    ASSERT_EQ(static_cast<size_t>(3), theme.Stops().size());
    for (const auto& stop : theme.Stops())
    {
        ASSERT_TRUE(std::isfinite(stop.position));
        ASSERT_GE(stop.position, 0.0f);
        ASSERT_LE(stop.position, 1.0f);
    }

    theme.AddStop(nanVal, 1, 2, 3);
    theme.AddStop(-3.0f, 4, 5, 6);
    theme.AddStop(4.0f, 7, 8, 9);
    for (const auto& stop : theme.Stops())
    {
        ASSERT_TRUE(std::isfinite(stop.position));
        ASSERT_GE(stop.position, 0.0f);
        ASSERT_LE(stop.position, 1.0f);
    }

    theme.UpdateStop(0, nanVal, 11, 22, 33);
    theme.UpdateStop(1, 5.0f, 44, 55, 66);
    for (const auto& stop : theme.Stops())
    {
        ASSERT_TRUE(std::isfinite(stop.position));
        ASSERT_GE(stop.position, 0.0f);
        ASSERT_LE(stop.position, 1.0f);
    }

    // Resulting LUT must remain fully valid and opaque.
    ASSERT_EQ(ColorTheme::LUT_SIZE, theme.Lut().size());
    for (uint32_t color : theme.Lut())
    {
        ASSERT_EQ(0xFFu, (color >> 24) & 0xFFu);
    }
}

TEST_CASE(ColorTheme, DirectionalLighting_OptionalReliefAsymmetryInteriorAndNewton)
{
    // Uniform mid-gray palette isolates lighting brightness cleanly from palette color changes.
    ColorTheme grayTheme;
    grayTheme.SetStops({ { 0.0f, 150, 150, 150 }, { 1.0f, 150, 150, 150 } });

    constexpr int W = 17;
    constexpr int H = 17;
    std::vector<float> hill(W * H, 10.0f);
    for (int y = 0; y < H; ++y)
    {
        for (int x = 0; x < W; ++x)
        {
            const float dx = static_cast<float>(x - W / 2);
            const float dy = static_cast<float>(y - H / 2);
            const float r2 = dx * dx + dy * dy;
            // Smooth hill peaking near center, with a 3x3 interior core at the very center.
            if (std::abs(x - W / 2) <= 1 && std::abs(y - H / 2) <= 1)
            {
                hill[static_cast<size_t>(y) * W + x] = -1.0f;
            }
            else
            {
                hill[static_cast<size_t>(y) * W + x] = 5.0f + 200.0f * std::exp(-r2 * 0.04f);
            }
        }
    }

    const uint32_t interiorColor = 0xFF010203u;
    std::vector<uint32_t> flatNull(W * H), flatOff(W * H), litNW(W * H), litSE(W * H);

    PaletteSettings palFlat{};
    palFlat.theme = grayTheme;
    palFlat.interiorColor = interiorColor;
    grayTheme.Recolor(hill, flatNull.data(), hill.size(), palFlat, RecolorContext{ FractalType::Mandelbrot, W });
    palFlat.lighting.enabled = false;
    grayTheme.Recolor(hill, flatOff.data(), hill.size(), palFlat, RecolorContext{ FractalType::Mandelbrot, W });
    ASSERT_TRUE(flatNull == flatOff);

    DirectionalLightingParams nw{};
    nw.enabled = true;
    nw.azimuthDeg = 135.0f; // Top-left
    nw.elevationDeg = 40.0f;
    nw.strength = 1.4f;

    DirectionalLightingParams se = nw;
    se.azimuthDeg = 315.0f; // Bottom-right

    PaletteSettings palNW = palFlat;
    palNW.lighting = nw;
    PaletteSettings palSE = palFlat;
    palSE.lighting = se;

    grayTheme.Recolor(hill, litNW.data(), hill.size(), palNW, RecolorContext{ FractalType::Mandelbrot, W });
    grayTheme.Recolor(hill, litSE.data(), hill.size(), palSE, RecolorContext{ FractalType::Mandelbrot, W });

    // Pure interior pixels remain untouched exact interiorColor.
    ASSERT_EQ(interiorColor, litNW[static_cast<size_t>(H / 2) * W + (W / 2)]);
    ASSERT_EQ(interiorColor, litSE[static_cast<size_t>(H / 2) * W + (W / 2)]);

    auto redOf = [](uint32_t bgra) { return static_cast<int>((bgra >> 16) & 0xFFu); };
    const size_t topLeftSlope = static_cast<size_t>(4) * W + 4;
    const size_t bottomRightSlope = static_cast<size_t>(12) * W + 12;

    // Top-left light illuminates top-left slope brighter than bottom-right slope.
    ASSERT_GT(redOf(litNW[topLeftSlope]), redOf(litNW[bottomRightSlope]) + 30);
    // Flipping azimuth 180 degrees reverses which slope is lit.
    ASSERT_GT(redOf(litSE[bottomRightSlope]), redOf(litSE[topLeftSlope]) + 30);
    ASSERT_NEAR(redOf(litNW[topLeftSlope]), redOf(litSE[bottomRightSlope]), 1);

    // Newton multi-basin values (bit-packed basin + iter) shade cleanly without overflow.
    std::vector<float> newton(W * H);
    for (int y = 0; y < H; ++y)
    {
        for (int x = 0; x < W; ++x)
        {
            const int root = (x < W / 2) ? 0 : 1;
            const float iter = 4.0f + static_cast<float>(x + y) * 1.5f;
            newton[static_cast<size_t>(y) * W + x] = EncodeNewtonIteration(root, iter);
        }
    }
    std::vector<uint32_t> newtonFlat(W * H), newtonLit(W * H);
    PaletteSettings infernoFlat{};
    infernoFlat.theme.SetPreset(PresetTheme::Inferno);
    PaletteSettings infernoLit = infernoFlat;
    infernoLit.lighting = nw;
    infernoFlat.theme.Recolor(newton, newtonFlat.data(), newton.size(), infernoFlat, RecolorContext{ FractalType::Newton, W });
    infernoLit.theme.Recolor(newton, newtonLit.data(), newton.size(), infernoLit, RecolorContext{ FractalType::Newton, W });
    ASSERT_FALSE(newtonFlat == newtonLit);
    for (uint32_t p : newtonLit)
    {
        ASSERT_EQ(0xFFu, (p >> 24) & 0xFFu);
    }

    // Non-finite lighting parameters must never cause out-of-bounds LUT indexing or UB.
    {
        const float nanVal = std::numeric_limits<float>::quiet_NaN();
        const float infVal = std::numeric_limits<float>::infinity();

        DirectionalLightingParams badStrength{};
        badStrength.enabled = true;
        badStrength.strength = nanVal;
        ASSERT_FALSE(badStrength.IsActive());
        badStrength.strength = infVal;
        ASSERT_FALSE(badStrength.IsActive());

        PaletteSettings palBadAngles = palFlat;
        palBadAngles.lighting.enabled = true;
        palBadAngles.lighting.azimuthDeg = nanVal;
        palBadAngles.lighting.elevationDeg = infVal;
        palBadAngles.lighting.strength = 1.0f;

        PaletteSettings palDefaultAngles = palFlat;
        palDefaultAngles.lighting.enabled = true;
        palDefaultAngles.lighting.azimuthDeg = 135.0f;
        palDefaultAngles.lighting.elevationDeg = 45.0f;
        palDefaultAngles.lighting.strength = 1.0f;

        std::vector<uint32_t> sanitizedOut(W * H), defaultOut(W * H);
        grayTheme.Recolor(hill, sanitizedOut.data(), hill.size(), palBadAngles, RecolorContext{ FractalType::Mandelbrot, W });
        grayTheme.Recolor(hill, defaultOut.data(), hill.size(), palDefaultAngles, RecolorContext{ FractalType::Mandelbrot, W });
        ASSERT_TRUE(sanitizedOut == defaultOut);
    }

    // Mixed interior/escaped boundary pixels (weight = 1.0, 1/4 escaped + 3/4 interior subpixels)
    // must receive the same specular weighting regardless of whether centerIter >= 0 or < 0.
    {
        std::vector<float> hillCenterEsc = hill;
        std::vector<float> hillCenterInt = hill;
        const size_t probeIdx = topLeftSlope;
        const float probeIter = hill[probeIdx];
        hillCenterInt[probeIdx] = -1.0f;

        std::vector<SubpixelSamples> subs{
            SubpixelSamples{ probeIdx, 1.0f, { probeIter, -1.0f, -1.0f, -1.0f } }
        };

        std::vector<uint32_t> outEsc(W * H), outInt(W * H);
        grayTheme.Recolor(hillCenterEsc, outEsc.data(), hill.size(), palNW, RecolorContext{ FractalType::Mandelbrot, W, &subs });
        grayTheme.Recolor(hillCenterInt, outInt.data(), hill.size(), palNW, RecolorContext{ FractalType::Mandelbrot, W, &subs });
        ASSERT_NEAR(redOf(outEsc[probeIdx]), redOf(outInt[probeIdx]), 1);
    }
}

TEST_CASE(ColorTheme, HistogramEqualization_ExpandsNarrowDynamicRangePreservesInteriorAndNewton)
{
    // 1. Narrow high-iteration band [12000, 12050] with interior pixels:
    //    Standard log mapping squeezes all escaped pixels into a tiny slice of the palette,
    //    whereas histogram equalization expands them across the full gradient.
    ColorTheme mono;
    mono.SetStops({ { 0.0f, 0, 0, 0 }, { 1.0f, 250, 250, 250 } });

    constexpr int W = 16;
    constexpr int H = 16;
    std::vector<float> narrow(W * H, -1.0f);
    for (int y = 0; y < H; ++y)
    {
        for (int x = 0; x < W; ++x)
        {
            const size_t idx = static_cast<size_t>(y) * W + x;
            if (x < 2)
            {
                narrow[idx] = -1.0f; // interior strip
            }
            else
            {
                narrow[idx] = 12000.0f + 50.0f * (static_cast<float>(y * W + x) / static_cast<float>(W * H - 1));
            }
        }
    }

    const HistogramCdf cdf = ColorTheme::BuildHistogramCdf(narrow, narrow.size(), FractalType::Mandelbrot);
    ASSERT_TRUE(cdf.valid);
    ASSERT_NEAR(0.0f, cdf.cdf.front(), 1e-6f);
    ASSERT_NEAR(1.0f, cdf.cdf.back(), 1e-6f);
    for (size_t i = 1; i < cdf.cdf.size(); ++i)
    {
        ASSERT_GE(cdf.cdf[i], cdf.cdf[i - 1]);
    }

    const uint32_t interiorColor = 0xFF112233u;
    std::vector<uint32_t> stdPixels(W * H), histPixels(W * H);
    PaletteSettings monoStd{};
    monoStd.theme = mono;
    monoStd.interiorColor = interiorColor;
    PaletteSettings monoHist = monoStd;
    monoHist.histogramEqualize = true;
    mono.Recolor(narrow, stdPixels.data(), narrow.size(), monoStd, RecolorContext{ FractalType::Mandelbrot, W, nullptr, false });
    mono.Recolor(narrow, histPixels.data(), narrow.size(), monoHist, RecolorContext{ FractalType::Mandelbrot, W, nullptr, false });

    int stdMinR = 255, stdMaxR = 0, histMinR = 255, histMaxR = 0;
    for (size_t i = 0; i < narrow.size(); ++i)
    {
        if (narrow[i] < 0.0f)
        {
            ASSERT_EQ(interiorColor, histPixels[i]);
            continue;
        }
        const int sr = static_cast<int>((stdPixels[i] >> 16) & 0xFFu);
        const int hr = static_cast<int>((histPixels[i] >> 16) & 0xFFu);
        stdMinR = std::min(stdMinR, sr);
        stdMaxR = std::max(stdMaxR, sr);
        histMinR = std::min(histMinR, hr);
        histMaxR = std::max(histMaxR, hr);
    }

    ASSERT_LT(stdMaxR - stdMinR, 25);   // Standard mapping has low contrast on [12000, 12050]
    ASSERT_GT(histMaxR - histMinR, 200); // Equalized mapping spans nearly the full [0, 250] gradient

    // 2. Uniform or all-interior buffers produce valid == false and safely fall back to standard coloring.
    std::vector<float> uniform(64, 42.0f);
    ASSERT_FALSE(ColorTheme::BuildHistogramCdf(uniform, uniform.size()).valid);
    std::vector<float> allInterior(64, -1.0f);
    ASSERT_FALSE(ColorTheme::BuildHistogramCdf(allInterior, allInterior.size()).valid);

    // Non-finite lookup inputs must return 0.0f without undefined behavior.
    ASSERT_EQ(0.0f, cdf.Lookup(std::numeric_limits<float>::quiet_NaN()));
    ASSERT_EQ(0.0f, cdf.Lookup(std::numeric_limits<float>::infinity()));
    ASSERT_EQ(0.0f, cdf.Lookup(-std::numeric_limits<float>::infinity()));

    // 3. Newton multi-basin values build a valid CDF and recolor cleanly.
    std::vector<float> newton(W * H);
    for (int y = 0; y < H; ++y)
    {
        for (int x = 0; x < W; ++x)
        {
            const int root = x % 3;
            const float iter = 100.0f + static_cast<float>(y * W + x) * 0.1f;
            newton[static_cast<size_t>(y) * W + x] = EncodeNewtonIteration(root, iter);
        }
    }
    const HistogramCdf newtonCdf = ColorTheme::BuildHistogramCdf(newton, newton.size(), FractalType::Newton);
    ASSERT_TRUE(newtonCdf.valid);
    PaletteSettings infernoStd{};
    infernoStd.theme.SetPreset(PresetTheme::Inferno);
    PaletteSettings infernoHist = infernoStd;
    infernoHist.histogramEqualize = true;
    std::vector<uint32_t> newtonStd(W * H), newtonHist(W * H);
    infernoStd.theme.Recolor(newton, newtonStd.data(), newton.size(), infernoStd, RecolorContext{ FractalType::Newton, W });
    infernoHist.theme.Recolor(newton, newtonHist.data(), newton.size(), infernoHist, RecolorContext{ FractalType::Newton, W });
    ASSERT_FALSE(newtonStd == newtonHist);
    for (uint32_t px : newtonHist)
    {
        ASSERT_EQ(0xFFu, (px >> 24) & 0xFFu);
    }

    // 4. Skewed fractal distribution (85% low-iteration background + 15% sparse high-iteration
    //    fine-detail tail): contrast-limited sublinear CDF must preserve generous dynamic range
    //    in the fine tail instead of letting the background monopolize >85% of the palette.
    {
        std::vector<float> skewed;
        skewed.reserve(1000);
        for (int i = 0; i < 850; ++i)
        {
            skewed.push_back(2.0f + 10.0f * (static_cast<float>(i) / 849.0f)); // iter in [2, 12]
        }
        for (int i = 0; i < 150; ++i)
        {
            skewed.push_back(20.0f + 980.0f * (static_cast<float>(i) / 149.0f)); // iter in [20, 1000]
        }

        const HistogramCdf skewedCdf = ColorTheme::BuildHistogramCdf(skewed, skewed.size(), FractalType::Mandelbrot);
        ASSERT_TRUE(skewedCdf.valid);
        const float tailStart = skewedCdf.Lookup(ColorTheme::MapIterationToPhase(20.0f, 1.0f));
        const float tailShare = 1.0f - tailStart;
        // Raw pixel-count CDF would crush this 15% tail to <= 0.15; sublinear CDF gives it > 0.45.
        ASSERT_GT(tailShare, 0.45f);

        // Multi-cycle mapping must produce strong, distinct color separation inside the fine tail.
        PaletteSettings electricHist{};
        electricHist.theme.SetPreset(PresetTheme::ElectricBlue);
        electricHist.histogramEqualize = true;
        std::vector<uint32_t> tailPixels(skewed.size());
        electricHist.theme.Recolor(skewed, tailPixels.data(), skewed.size(), electricHist,
            RecolorContext{ FractalType::Mandelbrot, 0, nullptr, false, &skewedCdf });

        double totalTailDiff = 0.0;
        for (size_t i = 851; i < skewed.size(); ++i)
        {
            const uint32_t a = tailPixels[i - 1];
            const uint32_t b = tailPixels[i];
            const double dr = static_cast<double>((a >> 16) & 0xFFu) - static_cast<double>((b >> 16) & 0xFFu);
            const double dg = static_cast<double>((a >> 8) & 0xFFu) - static_cast<double>((b >> 8) & 0xFFu);
            const double db = static_cast<double>(a & 0xFFu) - static_cast<double>(b & 0xFFu);
            totalTailDiff += std::sqrt(dr * dr + dg * dg + db * db);
        }
        ASSERT_GT(totalTailDiff / 149.0, 5.0);
    }
}

TEST_CASE(ColorTheme, NonFiniteInputs_MapIterationToPhaseAndRecolorAreSafe)
{
    const float qnan = std::numeric_limits<float>::quiet_NaN();
    const float pinf = std::numeric_limits<float>::infinity();
    const float ninf = -std::numeric_limits<float>::infinity();

    // MapIterationToPhase must return finite 0.0f for any non-finite or negative input.
    for (float bad : { qnan, pinf, ninf, -10.0f })
    {
        ASSERT_EQ(0.0f, ColorTheme::MapIterationToPhase(bad, 1.0f));
    }
    for (float badFreq : { qnan, pinf, ninf })
    {
        ASSERT_EQ(0.0f, ColorTheme::MapIterationToPhase(12.5f, badFreq));
    }

    // BuildHistogramCdf ignores non-finite values safely (requires >= 16 finite escaped samples).
    const std::vector<float> mixed = {
        qnan,  pinf,  ninf,  -1.0f,  2.0f,   5.0f,
        10.0f, 15.0f, 25.0f,  40.0f, 60.0f,  80.0f,
        qnan, 110.0f, 150.0f, pinf, 200.0f, 250.0f,
        300.0f, 350.0f, 400.0f, 500.0f, -1.0f, ninf
    };
    const HistogramCdf cdf = ColorTheme::BuildHistogramCdf(mixed, mixed.size(), FractalType::Mandelbrot);
    ASSERT_TRUE(cdf.valid);
    ASSERT_TRUE(std::isfinite(cdf.minVal));
    ASSERT_TRUE(std::isfinite(cdf.invSpan));

    const std::vector<float> onlyBad = { qnan, pinf, ninf, -1.0f };
    ASSERT_FALSE(ColorTheme::BuildHistogramCdf(onlyBad, onlyBad.size()).valid);

    // Recolor handles non-finite iterations, subpixels, frequency, phaseOffset, lighting, and histogram mode without UB.
    PaletteSettings badPal{};
    badPal.theme.SetPreset(PresetTheme::Inferno);
    badPal.frequency = qnan;
    badPal.phaseOffset = pinf;
    badPal.interiorColor = 0xFF223344u;
    badPal.lighting.enabled = true;
    badPal.lighting.azimuthDeg = qnan;
    badPal.lighting.elevationDeg = pinf;
    badPal.lighting.strength = 1.2f;
    badPal.histogramEqualize = true;

    std::vector<SubpixelSamples> badSubs{
        SubpixelSamples{ 0, qnan, { qnan, pinf, ninf, 10.0f } },
        SubpixelSamples{ 5, 1.0f, { qnan, -1.0f, 42.0f, pinf } }
    };

    for (FractalType ft : { FractalType::Mandelbrot, FractalType::Newton })
    {
        for (bool filter : { false, true })
        {
            std::vector<uint32_t> out(mixed.size(), 0u);
            badPal.theme.Recolor(mixed, out.data(), out.size(), badPal,
                RecolorContext{ ft, 6, &badSubs, filter });
            for (uint32_t px : out)
            {
                ASSERT_EQ(0xFFu, (px >> 24) & 0xFFu);
            }
        }
    }
}

TEST_CASE(ColorTheme, EncodeTrapPotential_RoundTripsMapIterationToPhase)
{
    for (double targetPhase : { 0.0, 0.25, 0.75, 1.5, 3.0, 6.0, 12.0 })
    {
        const float encodedIter = detail::EncodeTrapPotential(targetPhase);
        ASSERT_TRUE(std::isfinite(encodedIter));
        ASSERT_GE(encodedIter, 0.0f);
        const float roundTrippedPhase = ColorTheme::MapIterationToPhase(encodedIter, 1.0f);
        ASSERT_NEAR(static_cast<float>(targetPhase), roundTrippedPhase, 1e-4f);
    }
}



