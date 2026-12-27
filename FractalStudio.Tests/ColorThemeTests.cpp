#include "pch.h"
#include "TestHarness.h"
#include "PaletteSettings.h"
#include "PaletteTools.h"
#include "FractalFormulas.h"
#include "FractalEngine.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>

using namespace Fractal;

TEST_CASE(ColorTheme, Presets_CountAndNames)
{
    const auto& presets = GetAllPresets();
    ASSERT_GE(static_cast<int>(presets.size()), 8);

    std::vector<std::wstring> seenNames;
    for (auto preset : presets)
    {
        const std::wstring name = GetPresetName(preset);
        ASSERT_FALSE(name.empty());
        ASSERT_TRUE(name != L"Unknown");
        for (const auto& prev : seenNames)
        {
            ASSERT_TRUE(name != prev);
        }
        seenNames.push_back(name);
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

    // All colors must have fully opaque alpha (0xFF in the upper 8 bits) and span distinct hues.
    uint32_t firstColor = lut.front();
    bool hasVariation = false;
    for (uint32_t color : lut)
    {
        uint32_t alpha = (color >> 24) & 0xFF;
        ASSERT_EQ(0xFFu, alpha);
        if (color != firstColor) hasVariation = true;
    }
    ASSERT_TRUE(hasVariation);

    // Exact BGRA layout, endpoint fidelity, linear sRGB midpoint, and AverageRgb verification.
    ColorTheme custom;
    custom.SetStops({ { 0.0f, 255, 0, 128 }, { 1.0f, 0, 255, 64 } });
    ASSERT_EQ(0xFFFF0080u, custom.Lut().front());
    ASSERT_EQ(0xFF00FF40u, custom.Lut().back());
    const uint32_t mid = custom.Lut()[ColorTheme::LUT_SIZE / 2];
    ASSERT_LE(std::abs(static_cast<int>((mid >> 16) & 0xFFu) - 128), 1);
    ASSERT_LE(std::abs(static_cast<int>((mid >> 8) & 0xFFu) - 128), 1);
    ASSERT_LE(std::abs(static_cast<int>(mid & 0xFFu) - 96), 1);

    const uint32_t avg = custom.AverageRgb();
    ASSERT_EQ(0u, (avg >> 24) & 0xFFu);
    ASSERT_LE(std::abs(static_cast<int>((avg >> 16) & 0xFFu) - 128), 2);
    ASSERT_LE(std::abs(static_cast<int>((avg >> 8) & 0xFFu) - 128), 2);
    ASSERT_LE(std::abs(static_cast<int>(avg & 0xFFu) - 96), 2);
}

TEST_CASE(ColorTheme, CustomStops_AddRemoveUpdate)
{
    ColorTheme theme(PresetTheme::Monochrome);
    const size_t initialStops = theme.Stops().size();
    const uint32_t initialMidLut = theme.Lut()[ColorTheme::LUT_SIZE / 2];

    // Add stop and verify LUT updates immediately.
    theme.AddStop(0.5f, 255, 0, 128);
    ASSERT_EQ(initialStops + 1, theme.Stops().size());
    ASSERT_EQ(static_cast<int>(PresetTheme::Custom), static_cast<int>(theme.CurrentPreset()));
    const uint32_t afterAddMidLut = theme.Lut()[ColorTheme::LUT_SIZE / 2];
    ASSERT_NE(initialMidLut, afterAddMidLut);

    // Update stop with a new position and RGB color and verify LUT reflects the update.
    size_t addedIdx = 0;
    for (size_t i = 0; i < theme.Stops().size(); ++i)
    {
        if (theme.Stops()[i].r == 255 && theme.Stops()[i].g == 0 && theme.Stops()[i].b == 128)
        {
            addedIdx = i;
            break;
        }
    }
    theme.UpdateStop(addedIdx, 0.75f, 100, 200, 50);
    bool foundUpdated = false;
    size_t updatedIdx = 0;
    for (size_t i = 0; i < theme.Stops().size(); ++i)
    {
        if (theme.Stops()[i].r == 100 && theme.Stops()[i].g == 200 && theme.Stops()[i].b == 50)
        {
            ASSERT_NEAR(0.75f, theme.Stops()[i].position, 1e-5f);
            foundUpdated = true;
            updatedIdx = i;
            break;
        }
    }
    ASSERT_TRUE(foundUpdated);
    ASSERT_NE(afterAddMidLut, theme.Lut()[ColorTheme::LUT_SIZE / 2]);

    // Remove stop and verify LUT restores.
    theme.RemoveStop(updatedIdx);
    ASSERT_EQ(initialStops, theme.Stops().size());
    ASSERT_EQ(initialMidLut, theme.Lut()[ColorTheme::LUT_SIZE / 2]);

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

    // Phase shifted coloring should produce different colors across all samples
    PaletteSettings shifted = pal;
    shifted.phaseOffset = 0.5f;
    pal.theme.Recolor(iterBuffer, pixelsB.data(), pixelsB.size(), shifted);
    for (size_t i = 0; i < iterBuffer.size(); ++i)
    {
        ASSERT_NE(pixelsA[i], pixelsB[i]);
    }

    // Phase periodicity: +1.0 and -1.0 phase offset wrap back identically to 0.0
    std::vector<uint32_t> pixelsWrapPos(3, 0), pixelsWrapNeg(3, 0);
    PaletteSettings wrapPos = pal; wrapPos.phaseOffset = 1.0f;
    PaletteSettings wrapNeg = pal; wrapNeg.phaseOffset = -1.0f;
    pal.theme.Recolor(iterBuffer, pixelsWrapPos.data(), pixelsWrapPos.size(), wrapPos);
    pal.theme.Recolor(iterBuffer, pixelsWrapNeg.data(), pixelsWrapNeg.size(), wrapNeg);
    ASSERT_TRUE(pixelsA == pixelsWrapPos);
    ASSERT_TRUE(pixelsA == pixelsWrapNeg);

    // Frequency scaling changes palette mapping across samples
    std::vector<uint32_t> pixelsFreq(3, 0);
    PaletteSettings doubleFreq = pal;
    doubleFreq.frequency = 2.0f;
    pal.theme.Recolor(iterBuffer, pixelsFreq.data(), pixelsFreq.size(), doubleFreq);
    ASSERT_FALSE(pixelsA == pixelsFreq);

    // Inverted coloring should also differ
    std::vector<uint32_t> pixelsInv(3, 0);
    PaletteSettings inverted = pal;
    inverted.invert = true;
    pal.theme.Recolor(iterBuffer, pixelsInv.data(), pixelsInv.size(), inverted);
    ASSERT_FALSE(pixelsA == pixelsInv);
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

    // Preview should be fully populated with opaque pixels matching the theme's LUT endpoints and progression.
    for (uint32_t p : preview)
    {
        uint32_t alpha = (p >> 24) & 0xFF;
        ASSERT_EQ(0xFFu, alpha);
    }

    ASSERT_EQ(theme.Lut().front(), preview.front());
    ASSERT_EQ(theme.Lut().back(), preview.back());
    ASSERT_NE(preview.front(), preview.back());
    ASSERT_NE(preview.front(), preview[width / 2]);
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
    // Each row has a flat plateau at both ends (or alternates across rows for width == 1).
    // Only the unrelated next row's first pixel differs at the scanline seam, so it must not blur the preceding pixel.
    for (int width : { 1, 8, 11 })
    {
        std::vector<float> iterations(64 * width, 10.0f);
        if (width == 1)
        {
            for (size_t r = 32; r < iterations.size(); ++r)
            {
                iterations[r] = 10000.0f;
            }
        }
        else
        {
            for (size_t i = 0; i < iterations.size(); ++i)
            {
                if (i % static_cast<size_t>(width) < static_cast<size_t>(width / 2)) iterations[i] = 10000.0f;
            }
        }
        std::vector<uint32_t> pixels(iterations.size());
        pal.theme.Recolor(iterations, pixels.data(), pixels.size(), pal,
            RecolorContext{ FractalType::Mandelbrot, width });
        std::vector<float> flat{ 10.0f };
        uint32_t expected = 0;
        pal.theme.Recolor(flat, &expected, 1, pal);
        if (width == 1)
        {
            // Rows 0..30 have identical vertical neighbors (10.0f) and no horizontal neighbors, so they match flat 10.0f;
            // row 31 intentionally filters against its vertical neighbor (row 32 = 10000.0f).
            for (size_t r = 0; r < 31; ++r) ASSERT_EQ(expected, pixels[r]);
            ASSERT_NE(expected, pixels[31]);
        }
        else
        {
            for (size_t i = width - 1; i < pixels.size(); i += static_cast<size_t>(width))
            {
                ASSERT_EQ(expected, pixels[i]);
            }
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
    std::vector<uint32_t> flatOff(W * H), flatDisabledStrength(W * H), flatZeroStrength(W * H), litNW(W * H), litSE(W * H);

    PaletteSettings palFlat{};
    palFlat.theme = grayTheme;
    palFlat.interiorColor = interiorColor;
    grayTheme.Recolor(hill, flatOff.data(), hill.size(), palFlat, RecolorContext{ FractalType::Mandelbrot, W });

    PaletteSettings palDisabledWithStrength = palFlat;
    palDisabledWithStrength.lighting.enabled = false;
    palDisabledWithStrength.lighting.strength = 2.0f;
    grayTheme.Recolor(hill, flatDisabledStrength.data(), hill.size(), palDisabledWithStrength, RecolorContext{ FractalType::Mandelbrot, W });
    ASSERT_TRUE(flatOff == flatDisabledStrength);

    PaletteSettings palEnabledZeroStrength = palFlat;
    palEnabledZeroStrength.lighting.enabled = true;
    palEnabledZeroStrength.lighting.strength = 0.0f;
    ASSERT_FALSE(palEnabledZeroStrength.lighting.IsActive());
    grayTheme.Recolor(hill, flatZeroStrength.data(), hill.size(), palEnabledZeroStrength, RecolorContext{ FractalType::Mandelbrot, W });
    ASSERT_TRUE(flatOff == flatZeroStrength);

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
    std::vector<uint32_t> uniformStd(64), uniformHist(64);
    mono.Recolor(uniform, uniformStd.data(), uniform.size(), monoStd, RecolorContext{ FractalType::Mandelbrot, 8, nullptr, false });
    mono.Recolor(uniform, uniformHist.data(), uniform.size(), monoHist, RecolorContext{ FractalType::Mandelbrot, 8, nullptr, false });
    ASSERT_TRUE(uniformStd == uniformHist);

    std::vector<float> allInterior(64, -1.0f);
    ASSERT_FALSE(ColorTheme::BuildHistogramCdf(allInterior, allInterior.size()).valid);
    std::vector<uint32_t> allIntHist(64);
    mono.Recolor(allInterior, allIntHist.data(), allInterior.size(), monoHist, RecolorContext{ FractalType::Mandelbrot, 8, nullptr, false });
    for (uint32_t px : allIntHist)
    {
        ASSERT_EQ(interiorColor, px);
    }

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

TEST_CASE(ColorTheme, Interpolation_OkLabAndOkLchPreserveEndpointsAndAvoidMuddyMidpoints)
{
    const auto modes = GetAllGradientInterpolations();
    ASSERT_EQ(static_cast<size_t>(3), modes.size());
    ASSERT_TRUE(modes[0] == GradientInterpolation::Srgb);
    ASSERT_TRUE(modes[1] == GradientInterpolation::OkLab);
    ASSERT_TRUE(modes[2] == GradientInterpolation::OkLch);
    for (auto m : modes)
    {
        ASSERT_FALSE(GetGradientInterpolationName(m).empty());
        ASSERT_FALSE(std::string(GetGradientInterpolationToken(m)).empty());
    }

    // Round-trip accuracy of sRGB <-> OKLab across primaries, secondaries, neutrals, and saturated accents.
    const uint8_t samples[][3] = {
        { 0, 0, 0 }, { 255, 255, 255 }, { 128, 128, 128 },
        { 255, 0, 0 }, { 0, 255, 0 }, { 0, 0, 255 },
        { 0, 255, 255 }, { 255, 0, 255 }, { 255, 255, 0 },
        { 25, 110, 220 }, { 240, 140, 35 }
    };
    for (const auto& c : samples)
    {
        const auto lab = detail::SrgbToOkLab(c[0], c[1], c[2]);
        uint8_t r = 0, g = 0, b = 0;
        detail::OkLabToSrgb(lab.L, lab.a, lab.b, r, g, b);
        ASSERT_LE(std::abs(static_cast<int>(r) - static_cast<int>(c[0])), 2);
        ASSERT_LE(std::abs(static_cast<int>(g) - static_cast<int>(c[1])), 2);
        ASSERT_LE(std::abs(static_cast<int>(b) - static_cast<int>(c[2])), 2);
    }

    // Out-of-gamut chroma clamping produces valid finite RGB without overflow.
    uint8_t cr = 0, cg = 0, cb = 0;
    detail::OkLchToSrgb(0.75f, 0.9f, 2.0f, cr, cg, cb);
    ASSERT_TRUE(cr > 0 || cg > 0 || cb > 0);

    // Complementary red (255,0,0) -> cyan (0,255,255): sRGB collapses to muddy mid-gray,
    // while OKLCh preserves a vivid chromatic midpoint and all modes preserve exact endpoints.
    const std::vector<GradientStop> compStops = {
        { 0.0f, 255, 0, 0 },
        { 1.0f, 0, 255, 255 }
    };
    ColorTheme srgbTheme, oklabTheme, oklchTheme;
    srgbTheme.SetInterpolation(GradientInterpolation::Srgb);
    oklabTheme.SetInterpolation(GradientInterpolation::OkLab);
    oklchTheme.SetInterpolation(GradientInterpolation::OkLch);
    srgbTheme.SetStops(compStops);
    oklabTheme.SetStops(compStops);
    oklchTheme.SetStops(compStops);

    // SetStops and SetPreset preserve active interpolation.
    ASSERT_TRUE(oklabTheme.Interpolation() == GradientInterpolation::OkLab);
    ASSERT_TRUE(oklchTheme.Interpolation() == GradientInterpolation::OkLch);

    for (const ColorTheme* t : { &srgbTheme, &oklabTheme, &oklchTheme })
    {
        ASSERT_EQ(0xFFFF0000u, t->Lut().front());
        ASSERT_EQ(0xFF00FFFFu, t->Lut().back());
        for (uint32_t px : t->Lut())
        {
            ASSERT_EQ(0xFFu, (px >> 24) & 0xFFu);
        }
    }

    const size_t midIdx = ColorTheme::LUT_SIZE / 2;
    const uint32_t midSrgb = srgbTheme.Lut()[midIdx];
    const uint32_t midOkLab = oklabTheme.Lut()[midIdx];
    const uint32_t midOkLch = oklchTheme.Lut()[midIdx];
    ASSERT_NE(midSrgb, midOkLab);
    ASSERT_NE(midSrgb, midOkLch);

    auto chromaSpread = [](uint32_t bgra)
    {
        const int r = static_cast<int>((bgra >> 16) & 0xFFu);
        const int g = static_cast<int>((bgra >> 8) & 0xFFu);
        const int b = static_cast<int>(bgra & 0xFFu);
        return std::max({ r, g, b }) - std::min({ r, g, b });
    };
    ASSERT_LT(chromaSpread(midSrgb), 5);
    ASSERT_GT(chromaSpread(midOkLch), 60);

    // Shortest-arc hue wrap across 0/2pi: crimson -> scarlet must remain warm red/orange at midpoint, not green/cyan.
    ColorTheme wrapTheme;
    wrapTheme.SetInterpolation(GradientInterpolation::OkLch);
    wrapTheme.SetStops({ { 0.0f, 255, 0, 80 }, { 1.0f, 255, 80, 0 } });
    const uint32_t wrapMid = wrapTheme.Lut()[midIdx];
    const int wr = static_cast<int>((wrapMid >> 16) & 0xFFu);
    const int wg = static_cast<int>((wrapMid >> 8) & 0xFFu);
    const int wb = static_cast<int>(wrapMid & 0xFFu);
    ASSERT_GT(wr, 200);
    ASSERT_GT(wr, wg + 100);
    ASSERT_GT(wr, wb + 100);

    // Achromatic endpoint -> chromatic endpoint interpolates cleanly without NaN or hue jumps.
    ColorTheme grayToBlue;
    grayToBlue.SetInterpolation(GradientInterpolation::OkLch);
    grayToBlue.SetStops({ { 0.0f, 0, 0, 0 }, { 1.0f, 30, 120, 255 } });
    ASSERT_EQ(0xFF000000u, grayToBlue.Lut().front());
    ASSERT_EQ(0xFF1E78FFu, grayToBlue.Lut().back());
    const uint32_t gMid = grayToBlue.Lut()[midIdx];
    ASSERT_GT(static_cast<int>(gMid & 0xFFu), static_cast<int>((gMid >> 16) & 0xFFu));

    // SetPreset preserves active interpolation mode.
    ColorTheme presetInterp(PresetTheme::ElectricBlue);
    presetInterp.SetInterpolation(GradientInterpolation::OkLab);
    presetInterp.SetPreset(PresetTheme::Inferno);
    ASSERT_TRUE(presetInterp.Interpolation() == GradientInterpolation::OkLab);
    ASSERT_TRUE(presetInterp.CurrentPreset() == PresetTheme::Inferno);
}

TEST_CASE(ColorTheme, CosinePresetsAndHarmoniousRandomizerProduceValidCyclicPalettes)
{
    const auto presets = GetCosinePalettePresets();
    ASSERT_EQ(static_cast<size_t>(8), presets.size());
    for (const auto& preset : presets)
    {
        ASSERT_TRUE(preset.name != nullptr);
        ASSERT_FALSE(std::wstring_view(preset.name).empty());
        const auto stops = SampleCosinePalette(preset.params, 17);
        ASSERT_EQ(static_cast<size_t>(17), stops.size());
        ASSERT_NEAR(0.0f, stops.front().position, 1e-5f);
        ASSERT_NEAR(1.0f, stops.back().position, 1e-5f);
        // Seamlessly cyclic: start and end colors match within rounding, while intermediate stops vary.
        ASSERT_LE(std::abs(static_cast<int>(stops.front().r) - static_cast<int>(stops.back().r)), 2);
        ASSERT_LE(std::abs(static_cast<int>(stops.front().g) - static_cast<int>(stops.back().g)), 2);
        ASSERT_LE(std::abs(static_cast<int>(stops.front().b) - static_cast<int>(stops.back().b)), 2);
        bool hasIntermediateVariation = false;
        for (size_t i = 1; i + 1 < stops.size(); ++i)
        {
            if (std::abs(static_cast<int>(stops[i].r) - static_cast<int>(stops.front().r)) > 15 ||
                std::abs(static_cast<int>(stops[i].g) - static_cast<int>(stops.front().g)) > 15 ||
                std::abs(static_cast<int>(stops[i].b) - static_cast<int>(stops.front().b)) > 15)
            {
                hasIntermediateVariation = true;
                break;
            }
        }
        ASSERT_TRUE(hasIntermediateVariation);

        ColorTheme t;
        t.SetStops(stops);
        ASSERT_EQ(ColorTheme::LUT_SIZE, t.Lut().size());
    }

    // Analytic cosine formula check: a=(0.5,0.5,0.5), b=(0.5,0.5,0.5), c=(1,1,1), d=(0,0.25,0.5)
    // At t=0: cos(0)=1 -> R=255; cos(pi/2)=0 -> G=128; cos(pi)=-1 -> B=0.
    // At t=0.5: cos(pi)=-1 -> R=0; cos(3pi/2)=0 -> G=128; cos(2pi)=1 -> B=255.
    CosinePaletteParams analytic{};
    analytic.offset = { 0.5f, 0.5f, 0.5f };
    analytic.amplitude = { 0.5f, 0.5f, 0.5f };
    analytic.frequency = { 1.0f, 1.0f, 1.0f };
    analytic.phase = { 0.0f, 0.25f, 0.5f };
    const auto analyticStops = SampleCosinePalette(analytic, 5);
    ASSERT_EQ(static_cast<size_t>(5), analyticStops.size());
    ASSERT_EQ(255, analyticStops[0].r);
    ASSERT_LE(std::abs(static_cast<int>(analyticStops[0].g) - 128), 1);
    ASSERT_EQ(0, analyticStops[0].b);
    ASSERT_EQ(0, analyticStops[2].r);
    ASSERT_LE(std::abs(static_cast<int>(analyticStops[2].g) - 128), 1);
    ASSERT_EQ(255, analyticStops[2].b);

    // sampleCount < 2 clamps cleanly to at least 2 stops.
    const auto clampedStops = SampleCosinePalette(analytic, 1);
    ASSERT_GE(static_cast<int>(clampedStops.size()), 2);

    // Harmonious randomizer is deterministic per seed, varies across seeds, and produces valid cyclic stops.
    const auto g1 = GenerateHarmoniousPalette(42);
    const auto g1Repeat = GenerateHarmoniousPalette(42);
    const auto g2 = GenerateHarmoniousPalette(43);
    ASSERT_FALSE(g1.name.empty());
    ASSERT_EQ(g1.stops.size(), g1Repeat.stops.size());
    for (size_t i = 0; i < g1.stops.size(); ++i)
    {
        ASSERT_EQ(g1.stops[i].r, g1Repeat.stops[i].r);
        ASSERT_EQ(g1.stops[i].g, g1Repeat.stops[i].g);
        ASSERT_EQ(g1.stops[i].b, g1Repeat.stops[i].b);
    }

    bool differs = (g1.stops.size() != g2.stops.size());
    for (size_t i = 0; !differs && i < g1.stops.size(); ++i)
    {
        if (g1.stops[i].r != g2.stops[i].r || g1.stops[i].g != g2.stops[i].g || g1.stops[i].b != g2.stops[i].b)
        {
            differs = true;
        }
    }
    ASSERT_TRUE(differs);

    for (uint64_t seed = 0; seed < 20; ++seed)
    {
        const auto gen = GenerateHarmoniousPalette(seed);
        ASSERT_GE(static_cast<int>(gen.stops.size()), 5);
        ASSERT_NEAR(0.0f, gen.stops.front().position, 1e-5f);
        ASSERT_NEAR(1.0f, gen.stops.back().position, 1e-5f);
        ASSERT_EQ(gen.stops.front().r, gen.stops.back().r);
        ASSERT_EQ(gen.stops.front().g, gen.stops.back().g);
        ASSERT_EQ(gen.stops.front().b, gen.stops.back().b);
        ASSERT_TRUE(gen.interpolation == GradientInterpolation::OkLab || gen.interpolation == GradientInterpolation::OkLch);

        // Guaranteed dark-to-bright dynamic range across stops.
        float minL = 1.0f;
        float maxL = 0.0f;
        for (const auto& s : gen.stops)
        {
            const float L = detail::SrgbToOkLab(s.r, s.g, s.b).L;
            minL = std::min(minL, L);
            maxL = std::max(maxL, L);
        }
        ASSERT_GT(maxL - minL, 0.45f);
    }
}

TEST_CASE(ColorTheme, ExternalPaletteImport_ParsesMapUgrAndKfrAndRejectsMalformed)
{
    // 1. Fractint .map format (UTF-8 BOM, comments, RGB triplets, and >1024-entry subsampling).
    const std::string mapText =
        "\xEF\xBB\xBF"
        "  0   0  32  ; deep navy\n"
        " 30 144 255\n"
        "255 215   0\n"
        "255 255 255\n";
    const auto mapPals = ParseFractintMap(mapText, L"TestMap");
    ASSERT_EQ(static_cast<size_t>(1), mapPals.size());
    const auto& mapPal = mapPals[0];
    ASSERT_TRUE(mapPal.name == L"TestMap");
    ASSERT_EQ(static_cast<size_t>(4), mapPal.stops.size());
    ASSERT_EQ(0, mapPal.stops[0].r);
    ASSERT_EQ(32, mapPal.stops[0].b);
    ASSERT_EQ(255, mapPal.stops[3].r);
    ASSERT_EQ(255, mapPal.stops[3].g);
    ASSERT_EQ(255, mapPal.stops[3].b);

    // Large .map exceeding kMaxGradientStops is subsampled while preserving exact endpoints.
    std::string bigMap;
    bigMap.reserve(24000);
    for (int i = 0; i < 1500; ++i)
    {
        const int r = (i == 0) ? 12 : (i == 1499 ? 241 : (i % 256));
        bigMap += std::to_string(r) + " 100 200\n";
    }
    const auto bigMapPals = ParseFractintMap(bigMap, L"BigMap");
    ASSERT_EQ(static_cast<size_t>(1), bigMapPals.size());
    ASSERT_LE(bigMapPals[0].stops.size(), kMaxGradientStops);
    ASSERT_EQ(12, bigMapPals[0].stops.front().r);
    ASSERT_EQ(241, bigMapPals[0].stops.back().r);

    // 2. Ultra Fractal .ugr format: multi-gradient collection, comment containing 'gradient:',
    //    0x00BBGGRR BGR decoding, negative & >=400 wrap index handling, and skipping trailing opacity: section.
    const std::string ugrText =
        "FirstGrad {\n"
        "; gradient: comment that must be ignored\n"
        "gradient:\n"
        "  title=\"Ocean Fire\" smooth=yes\n"
        "  index=-40 color=255\n"         // wraps to 360 -> 0.9, RGB=(255,0,0)
        "  index=0 color=16711680\n"      // 0xFF0000 -> RGB=(0,0,255)
        "  index=200 color=65280\n"       // 0x00FF00 -> RGB=(0,255,0)
        "opacity:\n"
        "  smooth=no index=0 opacity=255 index=200 color=12345 opacity=128\n"
        "}\n"
        "SecondGrad {\n"
        "gradient:\n"
        "  title=\"Mono\" smooth=no\n"
        "  index=400 color=0\n"           // >= 400 switches to linear [0..maxRaw] scaling (1.0) without cyclic closure
        "  index=399 color=16777215\n"
        "}\n";
    const auto ugrPals = ParseUltraFractalUgr(ugrText, L"Fallback");
    ASSERT_EQ(static_cast<size_t>(2), ugrPals.size());
    ASSERT_TRUE(ugrPals[0].name == L"Ocean Fire");
    // 3 explicit nodes + cyclic closure stop at 1.0 matching stop 0.
    ASSERT_EQ(static_cast<size_t>(4), ugrPals[0].stops.size());
    ASSERT_EQ(0, ugrPals[0].stops[0].r);
    ASSERT_EQ(0, ugrPals[0].stops[0].g);
    ASSERT_EQ(255, ugrPals[0].stops[0].b);
    ASSERT_EQ(0, ugrPals[0].stops[1].r);
    ASSERT_EQ(255, ugrPals[0].stops[1].g);
    ASSERT_EQ(0, ugrPals[0].stops[1].b);
    ASSERT_EQ(255, ugrPals[0].stops[2].r);
    ASSERT_NEAR(0.9f, ugrPals[0].stops[2].position, 0.01f);
    ASSERT_NEAR(1.0f, ugrPals[0].stops[3].position, 1e-5f);
    ASSERT_EQ(ugrPals[0].stops[0].b, ugrPals[0].stops[3].b);
    ASSERT_TRUE(ugrPals[1].name == L"Mono");
    ASSERT_EQ(static_cast<size_t>(2), ugrPals[1].stops.size());
    ASSERT_NEAR(399.0f / 400.0f, ugrPals[1].stops[0].position, 1e-4f);
    ASSERT_EQ(255, ugrPals[1].stops[0].r);
    ASSERT_NEAR(1.0f, ugrPals[1].stops[1].position, 1e-5f);
    ASSERT_EQ(0, ugrPals[1].stops[1].r);

    // 3. Kalles Fraktaler .kfr / .kfp format (both Colors: and Palette: aliases).
    const std::string kfrText =
        "Re: -0.75\n"
        "Im: 0.1\n"
        "Colors: 10,20,30,100,150,200,250,240,230,\n";
    const auto kfrPals = ParseKallesFraktalerPalette(kfrText, L"KfrTest");
    ASSERT_EQ(static_cast<size_t>(1), kfrPals.size());
    const auto& kfrPal = kfrPals[0];
    ASSERT_EQ(static_cast<size_t>(3), kfrPal.stops.size());
    ASSERT_EQ(10, kfrPal.stops[0].r);
    ASSERT_EQ(20, kfrPal.stops[0].g);
    ASSERT_EQ(30, kfrPal.stops[0].b);
    ASSERT_EQ(250, kfrPal.stops[2].r);
    ASSERT_EQ(240, kfrPal.stops[2].g);
    ASSERT_EQ(230, kfrPal.stops[2].b);

    const std::string kfpAliasText = "Palette: 1,2,3, 4,5,6\n";
    const auto kfpAliasPals = ParseKallesFraktalerPalette(kfpAliasText, L"Alias");
    ASSERT_EQ(static_cast<size_t>(1), kfpAliasPals.size());
    ASSERT_EQ(static_cast<size_t>(2), kfpAliasPals[0].stops.size());
    ASSERT_EQ(1, kfpAliasPals[0].stops[0].r);
    ASSERT_EQ(6, kfpAliasPals[0].stops[1].b);

    // 4. ParseExternalPalettes extension dispatch and extensionless content auto-detection.
    ASSERT_EQ(static_cast<size_t>(1), ParseExternalPalettes(mapText, L"custom.map").size());
    ASSERT_EQ(static_cast<size_t>(2), ParseExternalPalettes(ugrText, L"custom.ugr").size());
    ASSERT_EQ(static_cast<size_t>(1), ParseExternalPalettes(kfrText, L"custom.kfr").size());
    ASSERT_EQ(static_cast<size_t>(1), ParseExternalPalettes(mapText, L"").size());
    ASSERT_EQ(static_cast<size_t>(2), ParseExternalPalettes(ugrText, L"").size());
    ASSERT_EQ(static_cast<size_t>(1), ParseExternalPalettes(kfrText, L"").size());

    // 5. File loader round-trip & malformed / missing file rejection.
    static std::atomic<uint64_t> seq{};
    const auto tmpPath = std::filesystem::temp_directory_path() /
        (L"fractal-pal-test-" + std::to_wstring(std::chrono::steady_clock::now().time_since_epoch().count()) +
         L"-" + std::to_wstring(++seq) + L".ugr");
    {
        std::ofstream out(tmpPath, std::ios::binary);
        out.write(ugrText.data(), static_cast<std::streamsize>(ugrText.size()));
    }
    const auto fromFile = LoadExternalPalettesFromFile(tmpPath);
    std::error_code ignored;
    std::filesystem::remove(tmpPath, ignored);
    ASSERT_EQ(static_cast<size_t>(2), fromFile.size());

    ASSERT_THROWS(LoadExternalPalettesFromFile(tmpPath), std::runtime_error);
    ASSERT_THROWS(ParseFractintMap("not a palette at all\n", L"Bad"), std::invalid_argument);
    ASSERT_THROWS(ParseUltraFractalUgr("BadGrad {\ngradient:\n  title=\"Empty\" smooth=yes\n}\n", L"Bad"), std::invalid_argument);
    ASSERT_THROWS(ParseKallesFraktalerPalette("Re: 0.0\nIm: 0.0\n", L"Bad"), std::invalid_argument);
    ASSERT_THROWS(ParseExternalPalettes("   ", L"empty.map"), std::invalid_argument);
}

TEST_CASE(ColorTheme, PaletteSettings_ValidationGuards)
{
    PaletteSettings ps{};
    ASSERT_TRUE(ps.HasValidFrequencyAndPhase());
    ASSERT_TRUE(ps.HasValidLighting());

    const float qnan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();

    ps.frequency = 0.0f;
    ASSERT_FALSE(ps.HasValidFrequencyAndPhase());
    ps.frequency = -1.0f;
    ASSERT_FALSE(ps.HasValidFrequencyAndPhase());
    ps.frequency = qnan;
    ASSERT_FALSE(ps.HasValidFrequencyAndPhase());
    ps.frequency = 1.0f;
    ps.phaseOffset = inf;
    ASSERT_FALSE(ps.HasValidFrequencyAndPhase());
    ps.phaseOffset = -0.25f;
    ASSERT_TRUE(ps.HasValidFrequencyAndPhase());

    ps.lighting.elevationDeg = DirectionalLightingParams::MinElevationDeg - 0.1f;
    ASSERT_FALSE(ps.HasValidLighting());
    ps.lighting.elevationDeg = DirectionalLightingParams::MaxElevationDeg + 0.1f;
    ASSERT_FALSE(ps.HasValidLighting());
    ps.lighting.elevationDeg = 45.0f;
    ps.lighting.strength = DirectionalLightingParams::MaxStrength + 0.1f;
    ASSERT_FALSE(ps.HasValidLighting());
    ps.lighting.strength = -0.1f;
    ASSERT_FALSE(ps.HasValidLighting());
    ps.lighting.strength = 1.0f;
    ps.lighting.azimuthDeg = qnan;
    ASSERT_FALSE(ps.HasValidLighting());
    ps.lighting.azimuthDeg = 135.0f;
    ASSERT_TRUE(ps.HasValidLighting());
}

TEST_CASE(ColorTheme, ColoredInteriorEncodingSubpixelsHistogramInvarianceAndDomainIsolatedLighting)
{
    // 1. EncodeInteriorPotential / DecodeInteriorPotential three-zone invariants & round-trip.
    ASSERT_TRUE(IsSolidInterior(-1.0f));
    ASSERT_FALSE(IsColoredInterior(-1.0f));
    ASSERT_FALSE(IsSolidInterior(0.0f));
    ASSERT_FALSE(IsColoredInterior(0.0f));
    ASSERT_FALSE(IsSolidInterior(12.5f));
    ASSERT_FALSE(IsColoredInterior(12.5f));
    ASSERT_TRUE(IsSolidInterior(std::numeric_limits<float>::quiet_NaN()));
    ASSERT_FALSE(IsColoredInterior(std::numeric_limits<float>::quiet_NaN()));
    ASSERT_TRUE(IsSolidInterior(-std::numeric_limits<float>::infinity()));
    ASSERT_FALSE(IsColoredInterior(-std::numeric_limits<float>::infinity()));

    for (double phase : { 0.0, 0.125, 0.5, 1.75, 4.2, 25.0 })
    {
        const float enc = EncodeInteriorPotential(phase);
        ASSERT_TRUE(std::isfinite(enc));
        ASSERT_TRUE(IsColoredInterior(enc));
        ASSERT_FALSE(IsSolidInterior(enc));
        ASSERT_LE(enc, -kInteriorPotentialOffset);
        ASSERT_NEAR(static_cast<float>(phase), DecodeInteriorPotential(enc), 1e-4f);
    }

    // 2. Colored interior renders using the active palette (never interiorColor), and 4x subpixels
    //    with all colored-interior samples are NEVER clobbered to interiorColor.
    PaletteSettings pal{};
    pal.theme.SetStops({ { 0.0f, 20, 40, 220 }, { 0.5f, 240, 200, 30 }, { 1.0f, 20, 40, 220 } });
    pal.interiorColor = 0xFF010203u; // Distinct sentinel color

    const float cInt = EncodeInteriorPotential(0.5);
    std::vector<float> buf{ -1.0f, cInt, cInt };
    std::vector<SubpixelSamples> subs{
        SubpixelSamples{ 2, 1.0f, { cInt, cInt, cInt, cInt } }
    };
    std::vector<uint32_t> out(3, 0u);
    pal.theme.Recolor(buf, out.data(), out.size(), pal, RecolorContext{ FractalType::Mandelbrot, 3, &subs, false });
    ASSERT_EQ(pal.interiorColor, out[0]); // Solid interior -> interiorColor
    ASSERT_NE(pal.interiorColor, out[1]); // Colored interior -> active palette
    ASSERT_EQ(out[1], out[2]);            // 4x identical colored interior subpixels match primary colored interior
    ASSERT_GT(static_cast<int>((out[1] >> 16) & 0xFFu), 200); // Near yellow stop (R ~ 240)

    // 3. Exterior HistogramCdf is invariant when solid interiors (-1) become colored interiors (<= -2).
    std::vector<float> solidField(64), coloredField(64);
    for (int i = 0; i < 64; ++i)
    {
        if (i < 24)
        {
            solidField[i] = -1.0f;
            coloredField[i] = EncodeInteriorPotential(static_cast<double>(i) * 0.15);
        }
        else
        {
            solidField[i] = 5.0f + static_cast<float>(i - 24) * 3.5f;
            coloredField[i] = solidField[i];
        }
    }
    const HistogramCdf cdfSolid = ColorTheme::BuildHistogramCdf(solidField, solidField.size(), FractalType::Mandelbrot);
    const HistogramCdf cdfColored = ColorTheme::BuildHistogramCdf(coloredField, coloredField.size(), FractalType::Mandelbrot);
    ASSERT_TRUE(cdfSolid.valid);
    ASSERT_TRUE(cdfColored.valid);
    ASSERT_EQ(cdfSolid.minVal, cdfColored.minVal);
    ASSERT_EQ(cdfSolid.invSpan, cdfColored.invSpan);
    ASSERT_TRUE(cdfSolid.cdf == cdfColored.cdf);

    // 4. Domain-isolated Sobel 3D lighting:
    //    (a) Coastline between flat exterior plateau (iter=20) and flat colored interior (phase=0.5)
    //        must have ZERO cliff halo on both sides (identical to unlit flat color for the flat region).
    constexpr int W = 9, H = 9;
    std::vector<float> coast(W * H);
    for (int y = 0; y < H; ++y)
    {
        for (int x = 0; x < W; ++x)
        {
            coast[static_cast<size_t>(y) * W + x] = (x < 4) ? 20.0f : EncodeInteriorPotential(0.5);
        }
    }
    PaletteSettings flatLit{};
    flatLit.theme.SetStops({ { 0.0f, 128, 128, 128 }, { 1.0f, 128, 128, 128 } });
    flatLit.interiorColor = 0xFF102030u;
    flatLit.lighting.enabled = true;
    flatLit.lighting.azimuthDeg = 0.0f;
    flatLit.lighting.elevationDeg = 35.0f;
    flatLit.lighting.strength = 1.5f;

    std::vector<uint32_t> coastLit(W * H);
    flatLit.theme.Recolor(coast, coastLit.data(), coast.size(), flatLit, RecolorContext{ FractalType::Mandelbrot, W });
    // Pixel (3, 4) is escaped directly adjacent to colored interior (4, 4); (1, 4) is deep inside flat exterior.
    // Pixel (4, 4) is colored interior directly adjacent to exterior (3, 4); (7, 4) is deep inside flat colored interior.
    ASSERT_EQ(coastLit[4 * W + 1], coastLit[4 * W + 3]);
    ASSERT_EQ(coastLit[4 * W + 7], coastLit[4 * W + 4]);

    //    (b) Sloped colored interior receives directional lighting modulation, while solid interior stays flat.
    std::vector<float> slopedInt(W * H);
    for (int y = 0; y < H; ++y)
    {
        for (int x = 0; x < W; ++x)
        {
            slopedInt[static_cast<size_t>(y) * W + x] = EncodeInteriorPotential(0.2 + 0.35 * x);
        }
    }
    PaletteSettings flatUnlit = flatLit;
    flatUnlit.lighting.enabled = false;
    std::vector<uint32_t> slopedLit(W * H), slopedBase(W * H);
    flatLit.theme.Recolor(slopedInt, slopedLit.data(), slopedInt.size(), flatLit, RecolorContext{ FractalType::Mandelbrot, W });
    flatUnlit.theme.Recolor(slopedInt, slopedBase.data(), slopedInt.size(), flatUnlit, RecolorContext{ FractalType::Mandelbrot, W });
    ASSERT_NE(slopedLit[4 * W + 4], slopedBase[4 * W + 4]);

    std::vector<float> allSolid(W * H, -1.0f);
    std::vector<uint32_t> solidLit(W * H);
    flatLit.theme.Recolor(allSolid, solidLit.data(), allSolid.size(), flatLit, RecolorContext{ FractalType::Mandelbrot, W });
    for (uint32_t px : solidLit)
    {
        ASSERT_EQ(flatLit.interiorColor, px);
    }
}

