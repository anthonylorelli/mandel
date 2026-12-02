#pragma once
#include "ColorTheme.h"
#include "FractalConfig.h"
#include <cmath>
#include <cstdint>

namespace Mandelbrot
{
    // Shared logarithmic phase curve constants — single source of truth for
    // ColorTheme::MapIterationToPhase, HeightFromIter, AutoExplore, EncodeTrapPotential,
    // and HLSL PhaseCurve.hlsli.
    inline constexpr float kPhaseLogScale = 1.6f;
    inline constexpr float kPhaseInvLogScale = 1.0f / kPhaseLogScale; // 0.625f
    inline constexpr float kPhaseKnee = 10.0f;
    inline constexpr float kPhaseInvKnee = 1.0f / kPhaseKnee;         // 0.1f

    struct PaletteSettings
    {
        ColorTheme theme{ PresetTheme::ElectricBlue };
        float frequency{ 1.0f };
        float phaseOffset{ 0.0f };
        bool invert{ false };
        uint32_t interiorColor{ 0xFF000000u };
        DirectionalLightingParams lighting{};
        bool histogramEqualize{ false };

        operator RecolorStyle() const noexcept
        {
            return RecolorStyle{ frequency, phaseOffset, invert, interiorColor, lighting, histogramEqualize };
        }

        bool HasValidFrequencyAndPhase() const noexcept
        {
            return std::isfinite(frequency) && (frequency > 0.0f) && std::isfinite(phaseOffset);
        }

        bool HasValidLighting() const noexcept
        {
            return std::isfinite(lighting.azimuthDeg) &&
                std::isfinite(lighting.elevationDeg) &&
                std::isfinite(lighting.strength) &&
                lighting.elevationDeg >= DirectionalLightingParams::MinElevationDeg &&
                lighting.elevationDeg <= DirectionalLightingParams::MaxElevationDeg &&
                lighting.strength >= DirectionalLightingParams::MinStrength &&
                lighting.strength <= DirectionalLightingParams::MaxStrength;
        }
    };

    struct ViewState
    {
        FractalConfig config{};
        PaletteSettings palette{};
    };
}
