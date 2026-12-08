#pragma once
#include "FractalCatalog.h"
#include "HighPrecision.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <span>

namespace Mandelbrot
{
    inline constexpr double DeepZoomThreshold = 1e11;
    inline constexpr double MaxZoom = 1e300;
    inline constexpr double MinZoom = 0.15;

    // Packs Newton root basin index (0..2) into the lowest 2 mantissa bits of (iter + 1.0f).
    // Biasing by +1.0f guarantees exponent >= 127 (immune to D3D11 FTZ) and preserves
    // identical 21-bit fractional precision (~5e-7) across all three roots without overflow.
    // Negative values (< 0.0f) remain reserved for unconverged interior pixels.
    inline float EncodeNewtonIteration(int root, float iter) noexcept
    {
        const float clamped = (std::isfinite(iter) && iter > 0.0f) ? iter : 0.0f;
        const uint32_t bits = std::bit_cast<uint32_t>(clamped + 1.0f);
        const uint32_t basin = static_cast<uint32_t>(std::clamp(root, 0, 2));
        return std::bit_cast<float>((bits & ~3u) | basin);
    }

    inline int NewtonBasin(float encoded) noexcept
    {
        if (!std::isfinite(encoded) || encoded < 0.0f) return -1;
        const uint32_t basin = std::bit_cast<uint32_t>(encoded) & 3u;
        return static_cast<int>(basin < 3u ? basin : 2u);
    }

    inline float DecodeNewtonSteps(float encoded) noexcept
    {
        if (!std::isfinite(encoded) || encoded < 0.0f) return -1.0f;
        const uint32_t bits = std::bit_cast<uint32_t>(encoded);
        return std::max(0.0f, std::bit_cast<float>(bits & ~3u) - 1.0f);
    }

    inline void DecodeNewtonIteration(float encoded, int& outRoot, float& outIter) noexcept
    {
        if (!std::isfinite(encoded) || encoded < 0.0f)
        {
            outRoot = -1;
            outIter = -1.0f;
            return;
        }
        const uint32_t bits = std::bit_cast<uint32_t>(encoded);
        const uint32_t basin = bits & 3u;
        outRoot = static_cast<int>(basin < 3u ? basin : 2u);
        outIter = std::max(0.0f, std::bit_cast<float>(bits & ~3u) - 1.0f);
    }

    // Three-zone single-float iteration buffer contract (synchronized with Shaders/PhaseCurve.hlsli):
    //   v >= 0.0f (finite)              : Escaped exterior (or converged Newton root)
    //   -2.0f < v < 0.0f or non-finite  : Solid interior (canonically -1.0f -> flat interiorColor)
    //   v <= -2.0f (finite)             : Colored interior carrying linear smooth phase (-v - 2.0f >= 0.0f)
    inline constexpr float kInteriorPotentialOffset = 2.0f;

    inline float EncodeInteriorPotential(double smoothPhase) noexcept
    {
        if (!std::isfinite(smoothPhase)) return -1.0f;
        const double clamped = std::clamp(smoothPhase, 0.0, 1e6);
        return -(kInteriorPotentialOffset + static_cast<float>(clamped));
    }

    inline bool IsColoredInterior(float encoded) noexcept
    {
        return std::isfinite(encoded) && encoded <= -kInteriorPotentialOffset;
    }

    inline bool IsSolidInterior(float encoded) noexcept
    {
        return !std::isfinite(encoded) || (encoded < 0.0f && encoded > -kInteriorPotentialOffset);
    }

    inline float DecodeInteriorPotential(float encoded) noexcept
    {
        if (!IsColoredInterior(encoded)) return -1.0f;
        return std::max(0.0f, -encoded - kInteriorPotentialOffset);
    }

    // Exterior orbit coloring style. EscapeTime is the classic smooth iteration coloring;
    // StripeAverage, OrbitTrap*, and DistanceEstimate evaluate geometric properties along each escaped orbit.
    enum class ColoringMode
    {
        EscapeTime = 0,
        StripeAverage = 1,
        OrbitTrapPoint = 2,
        OrbitTrapCross = 3,
        OrbitTrapRing = 4,
        DistanceEstimate = 5
    };

    struct ColoringModeDescriptor
    {
        ColoringMode mode;
        const wchar_t* displayName;
        std::span<const char* const> cliAliases;
    };

    inline const std::array<ColoringModeDescriptor, 6>& GetAllColoringModeDescriptors() noexcept
    {
        static constexpr const char* const kEscapeAliases[] = { "escapetime", "escapetimestandard", "standard", "escape" };
        static constexpr const char* const kStripeAliases[] = { "stripe", "stripeaverage", "stripes" };
        static constexpr const char* const kPointAliases[] = { "trappoint", "orbittrappoint", "orbittraporiginpoint", "point", "origin" };
        static constexpr const char* const kCrossAliases[] = { "trapcross", "orbittrapcross", "orbittrapcrossstalks", "cross", "stalks", "pickover" };
        static constexpr const char* const kRingAliases[] = { "trapring", "orbittrapring", "orbittrapunitring", "ring", "circle" };
        static constexpr const char* const kDemAliases[] = { "dem", "distance", "distanceestimate", "distanceestimation", "distanceestimatedem", "de" };

        static const std::array<ColoringModeDescriptor, 6> descriptors{{
            { ColoringMode::EscapeTime,       L"Escape Time (Standard)",      kEscapeAliases },
            { ColoringMode::StripeAverage,    L"Stripe Average",              kStripeAliases },
            { ColoringMode::OrbitTrapPoint,   L"Orbit Trap (Origin Point)",   kPointAliases  },
            { ColoringMode::OrbitTrapCross,   L"Orbit Trap (Cross / Stalks)", kCrossAliases  },
            { ColoringMode::OrbitTrapRing,    L"Orbit Trap (Unit Ring)",      kRingAliases   },
            { ColoringMode::DistanceEstimate, L"Distance Estimate (DEM)",     kDemAliases    }
        }};
        return descriptors;
    }

    inline const ColoringModeDescriptor& GetColoringModeDescriptor(ColoringMode mode) noexcept
    {
        const auto& descriptors = GetAllColoringModeDescriptors();
        for (const auto& desc : descriptors)
        {
            if (desc.mode == mode) return desc;
        }
        return descriptors[0];
    }

    inline constexpr std::array<ColoringMode, 6> GetAllColoringModes() noexcept
    {
        return {
            ColoringMode::EscapeTime,
            ColoringMode::StripeAverage,
            ColoringMode::OrbitTrapPoint,
            ColoringMode::OrbitTrapCross,
            ColoringMode::OrbitTrapRing,
            ColoringMode::DistanceEstimate
        };
    }

    inline wchar_t const* GetColoringModeName(ColoringMode mode) noexcept
    {
        return GetColoringModeDescriptor(mode).displayName;
    }

    // Orthogonal interior shading style for non-escaping points.
    enum class InteriorColoringMode
    {
        Solid = 0,
        AtomDomain = 1,
        MinOrbit = 2,
        InteriorDistance = 3
    };

    struct InteriorColoringModeDescriptor
    {
        InteriorColoringMode mode;
        const wchar_t* displayName;
        std::span<const char* const> cliAliases;
    };

    inline const std::array<InteriorColoringModeDescriptor, 4>& GetAllInteriorColoringModeDescriptors() noexcept
    {
        static constexpr const char* const kSolidAliases[] = { "solid", "solidclassic", "flat", "none", "classic", "off" };
        static constexpr const char* const kAtomAliases[] = { "atom", "atomdomain", "atomdomainperiod", "period", "periods" };
        static constexpr const char* const kMinOrbitAliases[] = { "minz", "minorbit", "orbittrapminz", "orbittrap", "interiortrap", "trap" };
        static constexpr const char* const kIntDistAliases[] = { "distance", "interiordistance", "interiordem", "idem", "multiplier", "conformal" };

        static const std::array<InteriorColoringModeDescriptor, 4> descriptors{{
            { InteriorColoringMode::Solid,            L"Solid (Classic)",      kSolidAliases    },
            { InteriorColoringMode::AtomDomain,       L"Atom-Domain (Period)", kAtomAliases     },
            { InteriorColoringMode::MinOrbit,         L"Orbit Trap (Min |z|)", kMinOrbitAliases },
            { InteriorColoringMode::InteriorDistance, L"Interior Distance",    kIntDistAliases  }
        }};
        return descriptors;
    }

    inline const InteriorColoringModeDescriptor& GetInteriorColoringModeDescriptor(InteriorColoringMode mode) noexcept
    {
        const auto& descriptors = GetAllInteriorColoringModeDescriptors();
        for (const auto& desc : descriptors)
        {
            if (desc.mode == mode) return desc;
        }
        return descriptors[0];
    }

    inline constexpr std::array<InteriorColoringMode, 4> GetAllInteriorColoringModes() noexcept
    {
        return {
            InteriorColoringMode::Solid,
            InteriorColoringMode::AtomDomain,
            InteriorColoringMode::MinOrbit,
            InteriorColoringMode::InteriorDistance
        };
    }

    inline wchar_t const* GetInteriorColoringModeName(InteriorColoringMode mode) noexcept
    {
        return GetInteriorColoringModeDescriptor(mode).displayName;
    }

    // Automatic selects supported CPU optimizations, including guarded deep-zoom
    // iteration skipping. Scalar retains unaccelerated reference arithmetic.
    // Gpu uses DirectCompute shaders with automatic CPU fallback when needed.
    enum class ExecutionMode
    {
        Automatic,
        Scalar,
        Gpu
    };

    struct ComplexOrbitPoint
    {
        double x;
        double y;
    };

    struct FractalConfig
    {
        FractalType fractalType{ FractalType::Mandelbrot };
        BigFloat hpCenterX{ -0.75 };
        BigFloat hpCenterY{ 0.0 };
        double zoom{ 1.0 }; // Viewport span = 3.0 / zoom
        int width{ 1024 };
        int height{ 768 };
        int maxIterations{ 500 };
        bool smooth{ true };
        ColoringMode coloringMode{ ColoringMode::EscapeTime };
        InteriorColoringMode interiorColoringMode{ InteriorColoringMode::Solid };
        int renderStride{ 1 };   // 1 = full per-pixel; 2..4 = adaptive coarse grid + smooth/edge reconstruction
        bool edgeRefine{ true }; // When renderStride > 1, refine high-contrast boundary cells per-pixel
        bool juliaSet{ false };  // Quadratic dynamical plane companion view
        BigFloat juliaX{ -0.75 };
        BigFloat juliaY{ 0.0 };
        // Internal non-serialized DEM span override used by BandRenderer::MakeSubRectCamera
        // so cropped horizontal strips match the full viewport's canonical DEM scale seamlessly.
        double demSpanOverride{ 0.0 };

        double CenterX() const noexcept { return hpCenterX.ToDouble(); }
        double CenterY() const noexcept { return hpCenterY.ToDouble(); }

        void SetCenter(double x, double y)
        {
            hpCenterX = BigFloat(x);
            hpCenterY = BigFloat(y);
        }

        void SetCenter(const BigFloat& x, const BigFloat& y)
        {
            hpCenterX = x;
            hpCenterY = y;
        }
    };

    // Canonical resolution-independent DEM reference step log: ln((spanX) / 1024.0),
    // computed in log space so zoom up to 1e300 never approaches subnormals.
    inline double ComputeDemLogRefStep(const FractalConfig& config) noexcept
    {
        constexpr double kDemRefWidth = 1024.0;
        if (config.demSpanOverride > 0.0 && std::isfinite(config.demSpanOverride))
        {
            return std::log(config.demSpanOverride) - std::log(kDemRefWidth);
        }
        const double safeZoom = (!std::isfinite(config.zoom) || config.zoom < 1e-12)
            ? 1e-12
            : std::min(config.zoom, MaxZoom);
        return std::log(3.0 / kDemRefWidth) - std::log(safeZoom);
    }
}
