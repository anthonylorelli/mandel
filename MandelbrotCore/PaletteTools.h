#pragma once

#include "ColorTheme.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Mandelbrot
{
    inline constexpr size_t kMaxExternalPaletteFileBytes = 2ULL * 1024ULL * 1024ULL; // 2 MiB safety cap

    struct CosinePaletteParams
    {
        std::array<float, 3> offset{ 0.5f, 0.5f, 0.5f };     // a
        std::array<float, 3> amplitude{ 0.5f, 0.5f, 0.5f };  // b
        std::array<float, 3> frequency{ 1.0f, 1.0f, 1.0f };  // c
        std::array<float, 3> phase{ 0.0f, 0.33f, 0.67f };    // d
    };

    struct CosinePalettePreset
    {
        const wchar_t* name;
        CosinePaletteParams params;
    };

    struct ImportedPalette
    {
        std::wstring name;
        std::vector<GradientStop> stops;
        GradientInterpolation interpolation{ GradientInterpolation::Srgb };
    };

    // Curated Inigo Quilez cosine palette presets (all seamlessly cyclic).
    std::span<const CosinePalettePreset> GetCosinePalettePresets() noexcept;

    // Evaluates c(t) = a + b * cos(2*pi*(c*t + d)) into `sampleCount` stops across [0, 1].
    std::vector<GradientStop> SampleCosinePalette(
        const CosinePaletteParams& params,
        size_t sampleCount = 17);

    // Deterministic OKLCh harmonious palette generator (analogous, complementary,
    // split-complementary, triadic, tetradic, or monochrome accent) with guaranteed
    // luminance contrast and seamless cyclic endpoints.
    ImportedPalette GenerateHarmoniousPalette(uint64_t seed);

    // Format-specific external fractal palette parsers (throw std::invalid_argument on error).
    std::vector<ImportedPalette> ParseFractintMap(std::string_view text, std::wstring_view defaultName = L"Imported MAP");
    std::vector<ImportedPalette> ParseUltraFractalUgr(std::string_view text, std::wstring_view defaultName = L"Imported UGR");
    std::vector<ImportedPalette> ParseKallesFraktalerPalette(std::string_view text, std::wstring_view defaultName = L"Imported KFR");

    // Auto-detects .map, .ugr/.upr, and .kfr/.kfp from filename hint and/or file content.
    std::vector<ImportedPalette> ParseExternalPalettes(
        std::string_view text,
        std::wstring_view filenameHint = {});

    // Reads an external palette file (up to kMaxExternalPaletteFileBytes) and parses all palettes within.
    std::vector<ImportedPalette> LoadExternalPalettesFromFile(const std::filesystem::path& path);
}
