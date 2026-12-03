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

    // Exterior orbit coloring style. EscapeTime is the classic smooth iteration coloring;
    // StripeAverage and OrbitTrap* evaluate geometric properties along each escaped orbit.
    enum class ColoringMode
    {
        EscapeTime = 0,
        StripeAverage = 1,
        OrbitTrapPoint = 2,
        OrbitTrapCross = 3,
        OrbitTrapRing = 4
    };

    struct ColoringModeDescriptor
    {
        ColoringMode mode;
        const wchar_t* displayName;
        std::span<const char* const> cliAliases;
    };

    inline const std::array<ColoringModeDescriptor, 5>& GetAllColoringModeDescriptors() noexcept
    {
        static constexpr const char* const kEscapeAliases[] = { "escapetime", "escapetimestandard", "standard", "escape" };
        static constexpr const char* const kStripeAliases[] = { "stripe", "stripeaverage", "stripes" };
        static constexpr const char* const kPointAliases[] = { "trappoint", "orbittrappoint", "orbittraporiginpoint", "point", "origin" };
        static constexpr const char* const kCrossAliases[] = { "trapcross", "orbittrapcross", "orbittrapcrossstalks", "cross", "stalks", "pickover" };
        static constexpr const char* const kRingAliases[] = { "trapring", "orbittrapring", "orbittrapunitring", "ring", "circle" };

        static const std::array<ColoringModeDescriptor, 5> descriptors{{
            { ColoringMode::EscapeTime,     L"Escape Time (Standard)",      kEscapeAliases },
            { ColoringMode::StripeAverage,  L"Stripe Average",              kStripeAliases },
            { ColoringMode::OrbitTrapPoint, L"Orbit Trap (Origin Point)",   kPointAliases  },
            { ColoringMode::OrbitTrapCross, L"Orbit Trap (Cross / Stalks)", kCrossAliases  },
            { ColoringMode::OrbitTrapRing,  L"Orbit Trap (Unit Ring)",      kRingAliases   }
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

    inline constexpr std::array<ColoringMode, 5> GetAllColoringModes() noexcept
    {
        return {
            ColoringMode::EscapeTime,
            ColoringMode::StripeAverage,
            ColoringMode::OrbitTrapPoint,
            ColoringMode::OrbitTrapCross,
            ColoringMode::OrbitTrapRing
        };
    }

    inline wchar_t const* GetColoringModeName(ColoringMode mode) noexcept
    {
        return GetColoringModeDescriptor(mode).displayName;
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
        int renderStride{ 1 };   // 1 = full per-pixel; 2..4 = adaptive coarse grid + smooth/edge reconstruction
        bool edgeRefine{ true }; // When renderStride > 1, refine high-contrast boundary cells per-pixel
        bool juliaSet{ false };  // Quadratic dynamical plane companion view
        BigFloat juliaX{ -0.75 };
        BigFloat juliaY{ 0.0 };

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
}
