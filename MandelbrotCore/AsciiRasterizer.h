#pragma once
#include "FractalConfig.h"
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace Mandelbrot
{
    inline constexpr double DefaultConsoleCharAspect = 2.0;
    inline constexpr double MinConsoleCharAspect = 0.5;
    inline constexpr double MaxConsoleCharAspect = 4.0;

    enum class AsciiColorMode
    {
        Auto = 0,
        None,
        Ansi256,
        TrueColor
    };

    enum class AsciiCharsetPreset
    {
        Standard = 0, // " .:-=+*#%@"
        Dense,        // " .,:;i1tfLCG08@"
        Detailed,     // 70-level ASCII ramp
        Simple,       // " .oO@#"
        Custom
    };

    struct AsciiCellHistory
    {
        float rampPos{ 0.0f };
        float linR{ 0.0f };
        float linG{ 0.0f };
        float linB{ 0.0f };
        uint16_t rampIdx{ 0 };
    };

    struct AsciiTemporalState
    {
        bool valid{ false };
        int cols{ 0 };
        int rows{ 0 };
        std::string charset;
        FractalConfig config{};
        std::vector<AsciiCellHistory> cells;

        void Reset() noexcept
        {
            valid = false;
            cells.clear();
        }
    };

    // Returns the built-in printable ASCII ramp (ordered dark-to-bright) for a preset.
    std::string GetAsciiCharset(AsciiCharsetPreset preset);
    const char* GetAsciiCharsetPresetName(AsciiCharsetPreset preset) noexcept;
    const char* GetAsciiColorModeName(AsciiColorMode mode) noexcept;

    // Validates that a custom charset has 2..65535 printable 7-bit ASCII characters (0x20..0x7E).
    bool IsValidAsciiCharset(std::string_view chars) noexcept;

    // Maps an 8-bit RGB color to the closest 8-bit ANSI 256-color palette index.
    uint8_t RgbToAnsi256(uint8_t r, uint8_t g, uint8_t b) noexcept;

    // Computes the vertical fractal pixel resolution for `rows` terminal rows and character aspect ratio.
    int ComputeAsciiPixelHeight(int rows, double charAspect) noexcept;

    // Computes supersampled fractal buffer dimensions for an ASCII canvas of `cols` x `rows`.
    void ComputeAsciiSupersampleDimensions(
        int cols,
        int rows,
        double charAspect,
        int& outPixelWidth,
        int& outPixelHeight) noexcept;

    // Converts a rendered iteration buffer and BGRA color buffer into an ASCII frame of `cols` x `rows`.
    // Each row ends with '\n'. Emits ANSI foreground escape sequences according to `resolvedColorMode`.
    std::string RenderAsciiFrame(
        const std::vector<float>& iterations,
        const std::vector<uint32_t>& bgraPixels,
        int pixelWidth,
        int pixelHeight,
        int cols,
        int rows,
        std::string_view charset,
        AsciiColorMode resolvedColorMode);

    // Renders an ASCII frame with camera-reprojected temporal filtering and character-index hysteresis
    // to suppress glyph jitter during zoom and pan animations while preserving sharp detail.
    std::string RenderAsciiFrameStabilized(
        const std::vector<float>& iterations,
        const std::vector<uint32_t>& bgraPixels,
        const FractalConfig& currentConfig,
        int cols,
        int rows,
        std::string_view charset,
        AsciiColorMode resolvedColorMode,
        AsciiTemporalState* temporalState);
}
