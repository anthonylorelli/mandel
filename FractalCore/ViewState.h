#pragma once
#include "FractalEngine.h"
#include "PaletteSettings.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>
#include <string>
#include <string_view>

namespace Fractal
{
    enum class AppTheme
    {
        System = 0,
        Light = 1,
        Dark = 2
    };

    inline constexpr std::array<AppTheme, 3> GetAllAppThemes() noexcept
    {
        return { AppTheme::System, AppTheme::Light, AppTheme::Dark };
    }

    inline constexpr wchar_t const* GetAppThemeName(AppTheme theme) noexcept
    {
        switch (theme)
        {
        case AppTheme::Light: return L"Light";
        case AppTheme::Dark: return L"Dark";
        case AppTheme::System:
        default: return L"System Default";
        }
    }

    inline constexpr AppTheme CycleAppTheme(AppTheme current) noexcept
    {
        switch (current)
        {
        case AppTheme::System: return AppTheme::Light;
        case AppTheme::Light: return AppTheme::Dark;
        case AppTheme::Dark:
        default: return AppTheme::System;
        }
    }

    inline constexpr bool IsSystemBackgroundDark(uint8_t r, uint8_t g, uint8_t b) noexcept
    {
        // Perceptual luma check matching Windows App SDK dark-mode guidance (5*G + 2*R + B <= 8*128).
        return (5 * static_cast<int>(g) + 2 * static_cast<int>(r) + static_cast<int>(b)) <= 1024;
    }

    inline constexpr bool IsDarkAppTheme(AppTheme theme, bool systemIsDark) noexcept
    {
        switch (theme)
        {
        case AppTheme::Light: return false;
        case AppTheme::Dark: return true;
        case AppTheme::System:
        default: return systemIsDark;
        }
    }

    enum class InspectorTab
    {
        Explore = 0,
        Color = 1,
        Motion = 2,
        Audio = 3
    };

    inline constexpr bool ShouldShowManualZoomTarget(bool autoPickTarget, bool zoomInDirection) noexcept
    {
        // Auto-Pick Target only overrides manual coordinates while zooming in;
        // zooming out always uses the manual target coordinates.
        return !autoPickTarget || !zoomInDirection;
    }

    inline std::wstring FormatIterationsSummaryHeader(int maxIterations, bool autoScale)
    {
        const int safeIterations = std::max(1, maxIterations);
        std::wstring header = L"Quality & Iterations \u00B7 ";
        header += autoScale ? L"Auto (" : L"Fixed (";
        header += std::to_wstring(safeIterations);
        header += L")";
        return header;
    }

    struct InspectorActiveState
    {
        bool juliaVisible{ false };
        bool juliaTourRunning{ false };
        bool colorCycling{ false };
        bool zoomAnimating{ false };
        bool audioActive{ false };

        constexpr bool ExploreActive() const noexcept { return juliaVisible || juliaTourRunning; }
        constexpr bool ColorActive() const noexcept { return colorCycling; }
        constexpr bool MotionActive() const noexcept { return zoomAnimating; }
        constexpr bool AudioActive() const noexcept { return audioActive; }
        constexpr bool AnyLiveActivity() const noexcept
        {
            return zoomAnimating || audioActive || colorCycling || juliaTourRunning;
        }
    };

    inline size_t CoordinateDecimalPlaces(double zoom)
    {
        if (!std::isfinite(zoom) || !(zoom > 0.0)) return 16;
        // Keep several guard digits beyond the viewport's pixel scale, up to BigFloat precision.
        const double depth = std::ceil(std::log10(std::clamp(zoom, 1.0, FractalEngine::MaxZoom)));
        return static_cast<size_t>(std::clamp(depth + 8.0, 16.0, 308.0));
    }

    inline std::wstring EscapeJsonString(std::wstring_view raw)
    {
        std::wstring escaped;
        escaped.reserve(raw.size());
        for (wchar_t wc : raw)
        {
            switch (wc)
            {
            case L'"':  escaped += L"\\\""; break;
            case L'\\': escaped += L"\\\\"; break;
            case L'\b': escaped += L"\\b"; break;
            case L'\f': escaped += L"\\f"; break;
            case L'\n': escaped += L"\\n"; break;
            case L'\r': escaped += L"\\r"; break;
            case L'\t': escaped += L"\\t"; break;
            default:
                if (static_cast<uint32_t>(wc) < 0x20u)
                {
                    constexpr wchar_t kHex[] = L"0123456789abcdef";
                    const uint32_t code = static_cast<uint32_t>(wc);
                    escaped += L"\\u00";
                    escaped.push_back(kHex[(code >> 4) & 0xFu]);
                    escaped.push_back(kHex[code & 0xFu]);
                }
                else
                {
                    escaped.push_back(wc);
                }
                break;
            }
        }
        return escaped;
    }

    inline std::wstring SerializeViewState(const ViewState& state)
    {
        const auto& config = state.config;
        const auto& palette = state.palette;
        const double safeZoom = (std::isfinite(config.zoom) && config.zoom > 0.0)
            ? std::clamp(config.zoom, FractalEngine::MinZoom, FractalEngine::MaxZoom)
            : 1.0;
        const float safeFreq = (std::isfinite(palette.frequency) && palette.frequency > 0.0f)
            ? palette.frequency
            : 1.0f;
        const float safePhase = std::isfinite(palette.phaseOffset) ? palette.phaseOffset : 0.0f;
        const float safeAzimuth = std::isfinite(palette.lighting.azimuthDeg)
            ? palette.lighting.azimuthDeg
            : 135.0f;
        const float safeElevation = std::isfinite(palette.lighting.elevationDeg)
            ? std::clamp(palette.lighting.elevationDeg,
                DirectionalLightingParams::MinElevationDeg,
                DirectionalLightingParams::MaxElevationDeg)
            : 45.0f;
        const float safeStrength = std::isfinite(palette.lighting.strength)
            ? std::clamp(palette.lighting.strength,
                DirectionalLightingParams::MinStrength,
                DirectionalLightingParams::MaxStrength)
            : 1.0f;

        std::wostringstream ss;
        ss.imbue(std::locale::classic());
        ss << std::setprecision(std::numeric_limits<double>::max_digits10);
        const size_t decimals = CoordinateDecimalPlaces(safeZoom);
        const auto& desc = GetFractalDescriptor(config.fractalType);
        const std::wstring fractalName = config.juliaSet
            ? (desc.juliaDisplayName ? std::wstring(desc.juliaDisplayName) : std::wstring(L"Julia Set"))
            : GetFractalTypeName(config.fractalType);
        const BigFloat safeCenterX = std::isfinite(config.CenterX()) ? config.hpCenterX : BigFloat(0.0);
        const BigFloat safeCenterY = std::isfinite(config.CenterY()) ? config.hpCenterY : BigFloat(0.0);
        ss << L"{\n"
           << L"  \"fractalType\": \"" << EscapeJsonString(fractalName) << L"\",\n"
           << L"  \"centerX\": \"" << EscapeJsonString(safeCenterX.ToWString(decimals)) << L"\",\n"
           << L"  \"centerY\": \"" << EscapeJsonString(safeCenterY.ToWString(decimals)) << L"\",\n"
           << L"  \"zoom\": " << safeZoom << L",\n";
        if (config.juliaSet)
        {
            const BigFloat safeJuliaX = std::isfinite(config.juliaX.ToDouble()) ? config.juliaX : BigFloat(0.0);
            const BigFloat safeJuliaY = std::isfinite(config.juliaY.ToDouble()) ? config.juliaY : BigFloat(0.0);
            ss << L"  \"juliaParameterX\": \"" << EscapeJsonString(safeJuliaX.ToWString(308)) << L"\",\n"
               << L"  \"juliaParameterY\": \"" << EscapeJsonString(safeJuliaY.ToWString(308)) << L"\",\n";
        }
        const int safeMaxIterations = std::clamp(config.maxIterations, 1, 100000000);
        ss
           << L"  \"width\": " << config.width << L",\n"
           << L"  \"height\": " << config.height << L",\n"
           << L"  \"maxIterations\": " << safeMaxIterations << L",\n"
           << L"  \"smooth\": " << (config.smooth ? L"true" : L"false") << L",\n";
        if (config.coloringMode != ColoringMode::EscapeTime)
            ss << L"  \"coloringMode\": \"" << EscapeJsonString(GetColoringModeName(config.coloringMode)) << L"\",\n";
        if (config.interiorColoringMode != InteriorColoringMode::Solid)
            ss << L"  \"interiorColoringMode\": \"" << EscapeJsonString(GetInteriorColoringModeName(config.interiorColoringMode)) << L"\",\n";
        ss << L"  \"frequency\": " << safeFreq << L",\n"
           << L"  \"phaseOffset\": " << safePhase << L",\n"
           << L"  \"invert\": " << (palette.invert ? L"true" : L"false") << L",\n"
           << L"  \"interiorColor\": " << palette.interiorColor << L",\n";
        if (palette.histogramEqualize)
            ss << L"  \"histogramEqualize\": true,\n";
        if (palette.lighting.enabled)
            ss << L"  \"lighting3d\": true,\n"
               << L"  \"lightAzimuth\": " << safeAzimuth << L",\n"
               << L"  \"lightElevation\": " << safeElevation << L",\n"
               << L"  \"lightStrength\": " << safeStrength << L",\n";
        ss << L"  \"theme\": \"" << EscapeJsonString(GetPresetName(palette.theme.CurrentPreset())) << L"\",\n";
        if (palette.theme.Interpolation() != GradientInterpolation::Srgb)
        {
            const std::string_view token(GetGradientInterpolationToken(palette.theme.Interpolation()));
            std::wstring wideToken(token.begin(), token.end());
            ss << L"  \"interpolation\": \"" << EscapeJsonString(wideToken) << L"\",\n";
        }
        ss << L"  \"gradientStops\": [";
        bool first = true;
        for (const auto& stop : palette.theme.Stops())
        {
            if (!first) ss << L",";
            first = false;
            const float safePos = std::isfinite(stop.position) ? std::clamp(stop.position, 0.0f, 1.0f) : 0.0f;
            ss << L"\n    {\"position\": " << safePos
               << L", \"r\": " << static_cast<unsigned>(stop.r)
               << L", \"g\": " << static_cast<unsigned>(stop.g)
               << L", \"b\": " << static_cast<unsigned>(stop.b) << L"}";
        }
        ss << L"\n  ]\n}";
        return ss.str();
    }

    inline std::wstring SerializeViewState(
        const FractalConfig& config, const ColorTheme& theme,
        float frequency, float phaseOffset, bool invert, uint32_t interiorColor,
        const DirectionalLightingParams& lighting = {},
        bool histogramEqualize = false)
    {
        ViewState state{};
        state.config = config;
        state.palette.theme = theme;
        state.palette.frequency = frequency;
        state.palette.phaseOffset = phaseOffset;
        state.palette.invert = invert;
        state.palette.interiorColor = interiorColor;
        state.palette.lighting = lighting;
        state.palette.histogramEqualize = histogramEqualize;
        return SerializeViewState(state);
    }
}
